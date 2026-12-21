#include "storage/smsysex.h"
#include "board_config.h"
#include "hid/hid_sysex.h"
#include "io/file.hpp"
#include "io/midi/midi_engine.h"
#include "io/midi/sysex.h"
#include "io/stall_bound.h"
#include "libdeluge/channel.h"
#include "libdeluge/file_directory.h"
#include "libdeluge/file_io.h"
#include "libdeluge/storage_busy.h"
#include "libdeluge/types.h"
#include "memory/heaps.h"
#include "runtime/app_loop.h"
#include "storage/byte_channel.h"
#include "storage/fs_status.h"
#include "storage/smsysex_pending.h"
#include "storage/storage_manager.h"
#include "util/boot.h"
#include "util/containers.h"
import std.compat;
import deluge.midi.device;
import deluge.midi.protocol;
#include "storage/storage_log.h"
#include <cstring>
import deluge.midi.seven_bit;

using namespace deluge::log::literals;
using deluge::storage::storage_log;

#define MAX_DIR_LINES 25

using deluge::storage::FsWireStatus;

std::optional<deluge::io::Directory> sxDir;
uint32_t dirOffsetCounter;

JsonSerializer jWriter;
std::string activeDirName;
/// How long the directory open for the front `dir` request has gone unanswered. See smSysex::getDirEntries().
deluge::io::StallBound dirOpenWait{deluge::storage::kSysExStallUs};
const size_t blockBufferMax = 1024;
const size_t sysexBufferMax = blockBufferMax + 256;
uint8_t* writeBlockBuffer = nullptr;
uint8_t* readBlockBuffer = nullptr;
const uint32_t MAX_OPEN_FILES = 4;

struct FILdata {
	std::string fName;
	uint32_t fileID;
	uint32_t LRUstamp = 0;
	uint32_t fSize = 0;
	uint32_t fPosition = 0; // file offset noted after last read/write operation.
	bool fileOpen = false;
	bool forWrite = false;
	// A `fid` is a WIRE concept the client owns, and the transfer is offset-addressed, so the path and
	// position below are everything a block needs -- nothing has to be held open across the ticks a
	// deferred operation spans.
};

int32_t FIDcounter = 1;
uint32_t LRUcounter = 1;

PLACE_SDRAM_BSS FILdata openFiles[MAX_OPEN_FILES];

namespace {

/// The last @p n bytes of @p path, for a log line: a long card path keeps the end that names its file.
std::string_view pathEnd(const std::string& path, std::size_t n) {
	return std::string_view{path}.substr(path.size() > n ? path.size() - n : 0);
}

// Freezes the wire's "err" attribute at today's FRESULT-numeric values (now carried by
// FsWireStatus, see storage/fs_status.h), independent of whatever backend implements
// file_io.h underneath — this is the permanent abstraction boundary between the companion
// protocol and deluge::io, not a migration shim. One accepted, documented collapse:
// Status::NOT_FOUND can't distinguish the original FR_NO_FILE from FR_NO_PATH (both already
// collapsed into DELUGE_ERR_NOT_FOUND at the boundary's original design); this always
// produces NoFile. Status::UNSUPPORTED has no real FRESULT analog; InvalidParameter is the
// closest fit. Status::NOT_EMPTY maps onto the original FRESULT's own FR_DENIED (7, already
// FsWireStatus::Denied above) — FatFS used that same code for "the target directory is not
// empty", so this isn't a new wire value, just a second Status producing an existing one.
FsWireStatus toWireStatus(deluge::io::Status status) {
	switch (status) {
	case deluge::io::Status::OK:
		return FsWireStatus::Ok;
	case deluge::io::Status::ERR:
	case deluge::io::Status::IO:
		return FsWireStatus::DiskErr;
	case deluge::io::Status::PARAM:
	case deluge::io::Status::UNSUPPORTED:
		return FsWireStatus::InvalidParameter;
	case deluge::io::Status::BUSY:
		return FsWireStatus::Locked;
	case deluge::io::Status::TIMEOUT:
		return FsWireStatus::Timeout;
	case deluge::io::Status::NODEV:
		return FsWireStatus::NotReady;
	case deluge::io::Status::NOT_FOUND:
		return FsWireStatus::NoFile;
	case deluge::io::Status::EXISTS:
		return FsWireStatus::Exist;
	case deluge::io::Status::NO_SPACE:
		return FsWireStatus::Denied;
	case deluge::io::Status::NO_FILESYSTEM:
		return FsWireStatus::NoFilesystem;
	case deluge::io::Status::WRITE_PROTECTED:
		return FsWireStatus::WriteProtected;
	case deluge::io::Status::NO_MEMORY:
		return FsWireStatus::NotEnoughCore;
	case deluge::io::Status::NOT_EMPTY:
		return FsWireStatus::Denied;
	}
	return FsWireStatus::DiskErr; // unreachable while the switch above stays exhaustive
}

// The wire's "date"/"time" ints are already FAT DOS-packed WORDs (the
// companion app speaks FatFS's native format directly) -- this decodes them
// into the boundary's portable DelugeTimestamp. Returns nullopt when both
// are zero, matching every existing call site's "date != 0 || time != 0"
// gate for "no timestamp requested."
std::optional<DelugeTimestamp> timestampFromWireDateTime(uint32_t date, uint32_t time) {
	if (date == 0 && time == 0) {
		return std::nullopt;
	}
	DelugeTimestamp ts{};
	ts.year = static_cast<uint16_t>(1980 + ((date >> 9) & 0x7F));
	ts.month = static_cast<uint8_t>((date >> 5) & 0x0F);
	ts.day = static_cast<uint8_t>(date & 0x1F);
	ts.hour = static_cast<uint8_t>((time >> 11) & 0x1F);
	ts.minute = static_cast<uint8_t>((time >> 5) & 0x3F);
	ts.second = static_cast<uint8_t>((time & 0x1F) * 2);
	return ts;
}

// Inverse of timestampFromWireDateTime — packs a portable DelugeTimestamp
// back into the wire's FAT DOS-packed WORD shape for getDirEntries's reply.
uint16_t wireDateFromTimestamp(const DelugeTimestamp& ts) {
	return static_cast<uint16_t>(((ts.year - 1980) << 9) | (ts.month << 5) | ts.day);
}

uint16_t wireTimeFromTimestamp(const DelugeTimestamp& ts) {
	return static_cast<uint16_t>((ts.hour << 11) | (ts.minute << 5) | (ts.second / 2));
}

// FAT attribute-byte bit flags for the wire's "attr" field (DOS/FAT fattrib format).
// Like FsWireStatus, these are frozen wire values inherited from FatFS, not live constants
// from the FatFS headers.
constexpr uint8_t kWireAttrReadOnly = 0x01;
constexpr uint8_t kWireAttrHidden = 0x02;
constexpr uint8_t kWireAttrSystem = 0x04;
constexpr uint8_t kWireAttrDirectory = 0x10;
constexpr uint8_t kWireAttrArchive = 0x20;

// Packs DelugeDirEntry's portable attribute flags back into the wire's raw
// FatFS fattrib byte shape.
uint8_t wireAttribFromFlags(const DelugeDirEntry& entry) {
	uint8_t attrib = 0;
	if (entry.is_read_only)
		attrib |= kWireAttrReadOnly;
	if (entry.is_hidden)
		attrib |= kWireAttrHidden;
	if (entry.is_system)
		attrib |= kWireAttrSystem;
	if (entry.is_directory)
		attrib |= kWireAttrDirectory;
	if (entry.is_archive)
		attrib |= kWireAttrArchive;
	return attrib;
}

} // namespace

const int MaxSysExLength = 1024;

struct SysExDataEntry {
	deluge::midi::GroupRef from; ///< The device and group the request came from, which the reply goes back to
	int32_t len;
	uint8_t data[sysexBufferMax]{};

	SysExDataEntry(deluge::midi::GroupRef forGroup, int32_t newLen) : from{forGroup}, len{newLen} {}
};

deluge::deque<SysExDataEntry> SysExQ;

deluge::runtime::JobId smSysex::jobId = deluge::runtime::kNoJob;

void smSysex::connectionGone(const deluge::midi::GroupProtocol& group) {
	for (SysExDataEntry& entry : SysExQ) {
		if (&entry.from.group() == &group) {
			deluge::midi::Device& device = entry.from.device();
			const deluge::midi::Route was = entry.from.reply_route().value_or(deluge::midi::Route{});
			entry.from =
			    deluge::midi::GroupRef{device, MidiEngine::gone_group(),
				                       deluge::midi::Route{.port = was.port, .group = was.group, .may_send = false}};
		}
	}
}

// The following constants assume that the messageID part ranges from 1 to SYSEX_MSGID_MAX
// and that SYSEX_MSGID_MAX is 1 less than a power of 2.
// It also assumes that MAX_SYSEX_SESSIONS is also 1 less than a power of 2.
const uint32_t MAX_SYSEX_SESSIONS = 15;
const uint32_t SYSEX_MSGID_MAX = 7;
const uint32_t SYSEX_MSGID_MASK = 0x07;
const uint32_t SYSEX_SESSION_MASK = 0x78;
const uint32_t SYSEX_SESSION_SHIFT = 3;

uint32_t session_mono_counter = 1;
uint32_t sessionLRU_array[MAX_SYSEX_SESSIONS + 1] = {0};

void smSysex::noteSessionIdUse(uint8_t msgId) {
	uint32_t sessionNum = (msgId & SYSEX_SESSION_MASK) >> SYSEX_SESSION_SHIFT;
	sessionLRU_array[sessionNum] = session_mono_counter++;
}

void smSysex::noteFileIdUse(FILdata* fp) {
	fp->LRUstamp = LRUcounter++;
}

// Returns the entry in the FILdata array for the given fid
FILdata* smSysex::entryForFID(uint32_t fid) {
	for (int i = 0; i < MAX_OPEN_FILES; ++i) {
		if (openFiles[i].fileID == fid) {
			return openFiles + i;
		}
	}
	return nullptr;
}

// Assign a FIL from our pool.
FILdata* smSysex::findEmptyFIL() {
	uint32_t LRUtime = 0xFFFFFFFF;
	uint32_t LRUindex = 0;

	for (int i = 0; i < MAX_OPEN_FILES; ++i) {
		if (!openFiles[i].fileOpen) {
			return openFiles + i;
		}
		else if (openFiles[i].LRUstamp < LRUtime) {
			LRUtime = openFiles[i].LRUstamp;
			LRUindex = i;
		}
	}
	// Close the abandoned file before we reuse the entry.
	FILdata* oldest = openFiles + LRUindex;
	closeFIL(oldest);
	return oldest;
}

void smSysex::startDirect(JsonSerializer& writer) {
	writer.reset();
	writer.setMemoryBased();
	writer.setSevenBit(); // a SysEx carries 7-bit bytes only
	uint8_t reply_hdr[7] = {0xf0, 0x00, 0x21, 0x7B, 0x01, SysEx::SysexCommands::Json, 0};
	writer.writeBlock(reply_hdr, sizeof(reply_hdr));
}

void smSysex::startReply(JsonSerializer& writer, JsonDeserializer& reader) {
	writer.reset();
	writer.setMemoryBased();
	writer.setSevenBit(); // a SysEx carries 7-bit bytes only
	uint8_t reply_hdr[7] = {0xf0, 0x00, 0x21, 0x7B, 0x01, SysEx::SysexCommands::JsonReply, reader.getReplySeqNum()};
	writer.writeBlock(reply_hdr, sizeof(reply_hdr));
}

void smSysex::sendMsg(deluge::midi::GroupRef from, JsonSerializer& writer) {
	writer.writeByte(0xF7);

	char* bitz = writer.getBufferPtr();
	int32_t bw = writer.bytesWritten();
	midiEngine.send_sysex(from, (const uint8_t*)bitz, bw);
};

/// Start the card work an open needs: a size for a read, an empty file for a write.
///
/// No handle is opened. What an open MEANS here is "the client may now name this file by fid", and
/// the transfer that follows is offset-addressed -- so a read needs only the size it must report, and
/// a write needs only the file to exist and be empty.
void smSysex::beginOpenFIL(const char* fPath, bool forWrite) {
	if (forWrite) {
		// Creates the parent, creates the file, truncates it -- what DELUGE_FILE_WRITE_CREATE meant.
		// The whole-file write creates the destination's parent itself, so `openFile` needs no separate
		// retry for a missing path.
		(void)deluge::storage::pathOpStart(deluge::storage::PathOp::CreateEmpty, fPath, nullptr, {});
		return;
	}
	(void)deluge::storage::pathOpStartBlock(deluge::storage::PathOp::Stat, fPath, 0, nullptr, 0);
}

/// Finish an open whose card work has landed, recording the fid the client will use.
FILdata* smSysex::finishOpenFIL(const char* fPath, bool forWrite, deluge::io::Status status,
                                deluge::storage::FsWireStatus* eCode) {
	*eCode = toWireStatus(status);
	if (status != deluge::io::Status::OK) {
		return nullptr;
	}
	FILdata* fp = findEmptyFIL();
	fp->fName = fPath;
	fp->fileID = FIDcounter++;
	noteFileIdUse(fp);
	// A write starts empty; a read reports the size the stat just measured.
	fp->fSize = forWrite ? 0 : deluge::storage::pathOpResultValue();
	fp->fileOpen = true;
	fp->forWrite = forWrite;
	fp->fPosition = 0;
	return fp;
}

FsWireStatus smSysex::closeFIL(FILdata* fp) {
	if (fp == nullptr) {
		return FsWireStatus::InvalidObject;
	}

	// Nothing to release: no handle was ever held. That is the point of the stateless design, and it
	// is why this cannot fail.
	const deluge::io::Status status = deluge::io::Status::OK;
	fp->fileOpen = false;
	fp->forWrite = false;
	fp->fSize = 0;
	return toWireStatus(status);
}

bool smSysex::openFile(deluge::midi::GroupRef from, JsonDeserializer& reader) {
	char const* tagName;
	std::string path;
	bool forWrite = false;
	uint32_t date = 0;
	uint32_t time = 0;
	reader.match('{');
	while (*(tagName = reader.readNextTagOrAttributeName())) {
		if (!strcmp(tagName, "write")) {
			forWrite = reader.readTagOrAttributeValueInt() != 0;
		}
		else if (!strcmp(tagName, "path")) {
			reader.readTagOrAttributeValueString(path);
		}
		else if (!strcmp(tagName, "date")) {
			date = reader.readTagOrAttributeValueInt();
		}
		else if (!strcmp(tagName, "time")) {
			time = reader.readTagOrAttributeValueInt();
		}
		else {
			reader.exitTag();
		}
	}
	reader.match('}');
	(void)date;
	(void)time;

	if (path.empty()) {
		return true;
	}

	// An open-for-write is a whole-file write of zero bytes, which creates the destination's parent
	// itself -- so there is nothing left for a createPathDirectories retry to fix.
	if (!deluge::storage::pathOpPending()) {
		beginOpenFIL(path.c_str(), forWrite);
		return false;
	}
	auto outcome = deluge::storage::pathOpCollectBlock(nullptr, nullptr);
	if (!outcome.has_value()) {
		return false;
	}
	FsWireStatus errCode = FsWireStatus::Ok;
	FILdata* fp = finishOpenFIL(path.c_str(), forWrite, *outcome, &errCode);
	const uint32_t fSize = (fp != nullptr) ? fp->fSize : 0;
	deluge::storage::pathOpClear();

	startReply(jWriter, reader);
	jWriter.writeOpeningTag("^open", false, true);
	jWriter.writeAttribute("fid", fp != nullptr ? fp->fileID : 0);
	jWriter.writeAttribute("size", fSize);
	jWriter.writeAttribute("err", static_cast<uint8_t>(errCode));
	jWriter.closeTag(true);

	sendMsg(from, jWriter);
	return true;
}

bool smSysex::closeFile(deluge::midi::GroupRef from, JsonDeserializer& reader) {
	int32_t fid = 0;
	char const* tagName;
	reader.match('{');
	while (*(tagName = reader.readNextTagOrAttributeName())) {
		if (!strcmp(tagName, "fid")) {
			fid = reader.readTagOrAttributeValueInt();
		}
		else {
			reader.exitTag();
		}
	}
	reader.match('}');

	FILdata* fd = entryForFID(fid);
	FsWireStatus errCode = closeFIL(fd);

	startReply(jWriter, reader);
	jWriter.writeOpeningTag("^close", false, true);
	jWriter.writeAttribute("fid", (uint32_t)fid);
	jWriter.writeAttribute("err", static_cast<uint8_t>(errCode));
	jWriter.closeTag(true);

	sendMsg(from, jWriter);
	return true; // nothing to wait for: closing releases no handle
}

bool smSysex::deleteFile(deluge::midi::GroupRef from, JsonDeserializer& reader) {
	char const* tagName;
	std::string path;
	reader.match('{');
	while (*(tagName = reader.readNextTagOrAttributeName())) {
		if (!strcmp(tagName, "path")) {
			reader.readTagOrAttributeValueString(path);
		}
		else {
			reader.exitTag();
		}
	}
	reader.match('}');

	if (path.empty()) {
		return true; // nothing asked for; nothing to reply to
	}
	storage_log::debug("sysex delete {}"_f, pathEnd(path, 64));

	if (!deluge::storage::pathOpPending()) {
		(void)deluge::storage::pathOpStart(deluge::storage::PathOp::Unlink, path.c_str(), nullptr, {});
		return false; // re-entered next tick, where this record is found and collected
	}
	auto outcome = deluge::storage::pathOpCollect();
	if (!outcome.has_value()) {
		return false; // still running
	}
	deluge::storage::pathOpClear();

	FsWireStatus errCode = toWireStatus(*outcome);
	startReply(jWriter, reader);
	jWriter.writeOpeningTag("^delete", false, true);
	jWriter.writeAttribute("err", static_cast<uint8_t>(errCode));
	jWriter.closeTag(true);
	sendMsg(from, jWriter);
	return true;
}

bool smSysex::createDirectory(deluge::midi::GroupRef from, JsonDeserializer& reader) {
	char const* tagName;
	std::string path;
	uint32_t date = 0;
	uint32_t time = 0;
	reader.match('{');
	while (*(tagName = reader.readNextTagOrAttributeName())) {
		if (!strcmp(tagName, "path")) {
			reader.readTagOrAttributeValueString(path);
		}
		else if (!strcmp(tagName, "date")) {
			date = reader.readTagOrAttributeValueInt();
		}
		else if (!strcmp(tagName, "time")) {
			time = reader.readTagOrAttributeValueInt();
		}
		else {
			reader.exitTag();
		}
	}
	reader.match('}');

	if (path.empty()) {
		return true; // nothing asked for
	}
	storage_log::debug("sysex mkdir {}"_f, pathEnd(path, 64));
	auto timestamp = timestampFromWireDateTime(date, time);

	// TWO operations in sequence, so this is the one handler that needs a stage. Stage 0 creates the
	// directory; stage 1 stamps it, but only if the creation succeeded and a timestamp was supplied.
	if (!deluge::storage::pathOpPending()) {
		(void)deluge::storage::pathOpStart(deluge::storage::PathOp::MkdirAll, path.c_str(), nullptr, {});
		deluge::storage::pathOpSetStage(0);
		return false;
	}
	auto outcome = deluge::storage::pathOpCollect();
	if (!outcome.has_value()) {
		return false;
	}
	deluge::io::Status status = *outcome;

	if (deluge::storage::pathOpStage() == 0 && status == deluge::io::Status::OK && timestamp.has_value()) {
		deluge::storage::pathOpClear();
		(void)deluge::storage::pathOpStart(deluge::storage::PathOp::SetTime, path.c_str(), nullptr, *timestamp);
		deluge::storage::pathOpSetStage(1);
		return false; // the stamp's own outcome is what the reply carries
	}
	deluge::storage::pathOpClear();

	startReply(jWriter, reader);
	jWriter.writeOpeningTag("^mkdir", false, true);
	jWriter.writeAttribute("path", path.c_str());
	jWriter.writeAttribute("err", static_cast<uint8_t>(toWireStatus(status)));
	jWriter.closeTag(true);
	sendMsg(from, jWriter);
	return true;
}

bool smSysex::rename(deluge::midi::GroupRef from, JsonDeserializer& reader) {
	char const* tagName;
	std::string fromName;
	std::string toName;
	reader.match('{');
	while (*(tagName = reader.readNextTagOrAttributeName())) {
		if (!strcmp(tagName, "from")) {
			reader.readTagOrAttributeValueString(fromName);
		}
		else if (!strcmp(tagName, "to")) {
			reader.readTagOrAttributeValueString(toName);
		}
		else {
			reader.exitTag();
		}
	}
	reader.match('}');

	if (fromName.empty() || toName.empty()) {
		return true; // nothing asked for
	}
	{
		storage_log::debug("sysex rename {} to {}"_f, deluge::site::capped<56>(pathEnd(fromName, 56)),
		                   deluge::site::capped<56>(pathEnd(toName, 56)));
		if (!deluge::storage::pathOpPending()) {
			(void)deluge::storage::pathOpStart(deluge::storage::PathOp::Rename, fromName.c_str(), toName.c_str(), {});
			return false;
		}
		auto outcome = deluge::storage::pathOpCollect();
		if (!outcome.has_value()) {
			return false;
		}
		deluge::storage::pathOpClear();

		FsWireStatus errCode = toWireStatus(*outcome);
		startReply(jWriter, reader);
		jWriter.writeOpeningTag("^rename", false, true);
		jWriter.writeAttribute("from", fromName.c_str());
		jWriter.writeAttribute("to", toName.c_str());
		jWriter.writeAttribute("err", static_cast<uint8_t>(errCode));
		jWriter.closeTag(true);
		sendMsg(from, jWriter);
	}
	return true;
}

// Returns a block of directory entries as a Json array.
bool smSysex::getDirEntries(deluge::midi::GroupRef from, JsonDeserializer& reader) {
	std::string path;
	path = "/";
	uint32_t lineOffset = 0;
	uint32_t linesWanted = 20;

	FsWireStatus errCode = FsWireStatus::Ok;
	char const* tagName;
	reader.match('{');
	while (*(tagName = reader.readNextTagOrAttributeName())) {
		if (!strcmp(tagName, "offset")) {
			lineOffset = reader.readTagOrAttributeValueInt();
		}
		else if (!strcmp(tagName, "lines")) {
			linesWanted = reader.readTagOrAttributeValueInt();
		}
		else if (!strcmp(tagName, "path")) {
			reader.readTagOrAttributeValueString(path);
		}
		else {
			reader.exitTag();
		}
	}
	reader.match('}');
	if (linesWanted > MAX_DIR_LINES)
		linesWanted = MAX_DIR_LINES;
	// We should pick up on path changes and out-of-order offset requests.

	if (lineOffset == 0 || activeDirName != path || lineOffset != dirOffsetCounter) {
		// The OPEN goes through the directory channel -- a separate channel from the byte one this
		// handler otherwise uses. Only the open touches the card: `readdir` walks the snapshot the
		// open took, in memory.
		auto opened = openDirectoryForSysex(path.c_str(), &errCode);
		if (!opened.has_value()) {
			if (errCode == FsWireStatus::Ok) {
				// Still opening, so this request stays at the front and is re-entered next tick -- but not for good. An
				// open the channel never answers would leave it, and every request queued behind it, unanswered.
				if (!dirOpenWait.tick()) {
					return false;
				}
				errCode = FsWireStatus::Timeout;
			}
			dirOpenWait.reset();
			// The reply carries no entries: nothing of an earlier listing may go back as this request's contents.
			sxDir.reset();
			activeDirName.clear();
			goto errorFound;
		}
		dirOpenWait.reset();
		sxDir = std::move(*opened);
		dirOffsetCounter = 0;
		activeDirName = path;
		if (lineOffset > 0) {
			for (uint32_t ix = 0; ix < lineOffset; ++ix) {
				auto entry = sxDir->read();
				if (!entry.has_value()) {
					errCode = toWireStatus(entry.error());
					break;
				}
				if (!entry->has_value()) {
					break;
				}
				dirOffsetCounter++;
			}
		}
	}
errorFound:;
	jWriter.reset();
	jWriter.setMemoryBased();
	startReply(jWriter, reader);
	jWriter.writeOpeningTag("^dir", false, true);
	jWriter.writeArrayStart("list", true, false);

	for (uint32_t ix = 0; ix < linesWanted && sxDir.has_value(); ++ix) {
		auto entry = sxDir->read();
		if (!entry.has_value() || !entry->has_value()) {
			break;
		}
		const DelugeDirEntry& fno = **entry;

		jWriter.writeOpeningTag(NULL, true);
		jWriter.writeAttribute("name", fno.name);
		jWriter.writeAttribute("size", fno.size);
		jWriter.writeAttribute("date", wireDateFromTimestamp(fno.modified_time));
		jWriter.writeAttribute("time", wireTimeFromTimestamp(fno.modified_time));

		// AM_RDO  0x01 Read only
		// AM_HID  0x02 Hidden
		// AM_SYS  0x04 System

		// AM_DIR  0x10 Directory
		// AM_ARC  0x20 Archive
		jWriter.writeAttribute("attr", wireAttribFromFlags(fno));

		jWriter.closeTag();
		dirOffsetCounter++;
	}
	jWriter.writeArrayEnding("list", true, false);
	jWriter.writeAttribute("err", static_cast<uint8_t>(errCode));
	jWriter.closeTag(true);
	sendMsg(from, jWriter);
	return true;
}

/// Open `path` through the directory channel, or synchronously when it is not in use.
std::optional<deluge::io::Directory> smSysex::openDirectoryForSysex(const char* path, FsWireStatus* outCode) {
	*outCode = FsWireStatus::Ok;
	if (!deluge::boot::finished()) {
		// Blocking is legal during boot, when there is no channel driver running to wait for.
		deluge::storage::bytes::noteIoTier(deluge::storage::bytes::IoTier::Sysex);
		auto opened = deluge::io::Directory::open(path);
		if (!opened.has_value()) {
			*outCode = toWireStatus(opened.error());
			return std::nullopt;
		}
		return std::move(*opened);
	}

	DelugeHandle handle = DELUGE_HANDLE_NONE;
	DelugeStatus status = DELUGE_OK;
	switch (deluge_file_directory_collect(path, &handle, &status)) {
	case DELUGE_CHANNEL_READY:
		// The handle is ours now, and closing it is not optional -- `adopt` is what puts it back
		// under RAII, and `sxDir` holds it until the next open replaces it.
		return deluge::io::Directory::adopt(handle);
	case DELUGE_CHANNEL_UNKNOWN:
		// "Request it (again)" -- the documented meaning, and where the FIRST request is issued.
		deluge_file_directory_request(path, false);
		return std::nullopt;
	case DELUGE_CHANNEL_PENDING:
		return std::nullopt;
	case DELUGE_CHANNEL_FAILED:
	default:
		*outCode = toWireStatus(deluge::io::to_status(status));
		return std::nullopt;
	}
}

bool smSysex::readBlock(deluge::midi::GroupRef from, JsonDeserializer& reader) {
	char const* tagName;
	uint32_t addr = 0;
	uint32_t size = blockBufferMax;
	int32_t fid = 0;

	auto repSN = reader.getReplySeqNum();
	reader.match('{');
	while (*(tagName = reader.readNextTagOrAttributeName())) {
		if (!strcmp(tagName, "fid")) {
			fid = reader.readTagOrAttributeValueInt();
		}
		else if (!strcmp(tagName, "addr")) {
			addr = reader.readTagOrAttributeValueInt();
		}
		else if (!strcmp(tagName, "size")) {
			size = reader.readTagOrAttributeValueInt();
			if (size > blockBufferMax)
				size = blockBufferMax;
		}
		else {
			reader.exitTag();
		}
	}
	reader.match('}');

	FILdata* fp = entryForFID(fid);
	FsWireStatus errCode = FsWireStatus::Ok;

	if (fp == nullptr || !fp->fileOpen) {
		errCode = FsWireStatus::NotEnabled;
	}
	// What the reply sends, set only once a read lands in the buffer: nothing is sent from the request's address
	// (main #5385)
	uint8_t* srcAddr = nullptr;
	if (errCode == FsWireStatus::Ok) {
		if (!readBlockBuffer && fp) {
			readBlockBuffer = (uint8_t*)deluge::memory::alloc_sdram(blockBufferMax);
		}

		if (readBlockBuffer && fp) {
			noteFileIdUse(fp);
			// One request carrying the path and the address. The seek is gone: the operation is
			// offset-addressed, so there is no position to move and nothing held open between blocks.
			if (!deluge::storage::pathOpPending()) {
				(void)deluge::storage::pathOpStartBlock(deluge::storage::PathOp::ReadAt, fp->fName.c_str(), addr,
				                                        nullptr, size);
				return false;
			}
			uint32_t got = 0;
			auto outcome = deluge::storage::pathOpCollectBlock(readBlockBuffer, &got);
			if (!outcome.has_value()) {
				return false;
			}
			deluge::storage::pathOpClear();
			if (*outcome == deluge::io::Status::OK) {
				// A SHORT count is end-of-file, not a failure -- the client detects the end that way.
				size = got;
				srcAddr = readBlockBuffer;
				fp->fPosition = addr + got;
			}
			else {
				size = 0;
			}
			errCode = toWireStatus(*outcome);
		}
		else {
			// No buffer to read into: say so, and send nothing
			errCode = FsWireStatus::NotEnoughCore;
			size = 0;
		}
	}
	else {
		size = 0;
	}
	startReply(jWriter, reader);
	jWriter.writeOpeningTag("^read", false, true);
	jWriter.writeAttribute("fid", fid);
	jWriter.writeAttribute("addr", addr);
	jWriter.writeAttribute("size", size);
	jWriter.writeAttribute("err", static_cast<uint8_t>(errCode));
	jWriter.closeTag(true);

	jWriter.writeByte(0); // spacer between Json and encoded block.

	uint8_t working[8];
	if (size == 0) {
		storage_log::debug("Read size 0"_f);
	}
	for (uint32_t ix = 0; ix < size; ix += 7) {
		int pktSize = 7;
		if (ix + pktSize > size) {
			pktSize = size - ix;
		}
		uint8_t hiBits = 0;
		uint8_t rotBit = 1;
		for (int i = 1; i <= pktSize; ++i) {
			working[i] = (*srcAddr) & 0x7F;
			if ((*srcAddr) & 0x80) {
				hiBits |= rotBit;
			}
			srcAddr++;
			rotBit <<= 1;
		}
		working[0] = hiBits;
		jWriter.writeBlock(working, pktSize + 1);
	}
	sendMsg(from, jWriter);
	return true;
}

bool smSysex::writeBlock(deluge::midi::GroupRef from, JsonDeserializer& reader) {
	char const* tagName;
	uint32_t fileId = 0;
	uint32_t addr = 0;
	uint32_t size = blockBufferMax;
	reader.match('{');
	while (*(tagName = reader.readNextTagOrAttributeName())) {
		if (!strcmp(tagName, "addr")) {
			addr = reader.readTagOrAttributeValueInt();
		}
		else if (!strcmp(tagName, "size")) {
			size = reader.readTagOrAttributeValueInt();
			if (size > blockBufferMax)
				size = blockBufferMax;
		}
		else if (!strcmp(tagName, "fid")) {
			fileId = reader.readTagOrAttributeValueInt();
		}
		else {
			reader.exitTag();
		}
	}
	if (!writeBlockBuffer) {
		writeBlockBuffer = (uint8_t*)deluge::memory::alloc_sdram(blockBufferMax);
	}
	reader.match('}');
	reader.match('}'); // skip box too.

	char aChar;
	if (reader.peekChar(&aChar) && aChar != 0) {
		storage_log::warn("Missing Separater error in writeBlock"_f);
	}
	// Without a buffer there's nowhere to decode the block to - report it rather than unpack through a null pointer
	uint32_t decodedSize = writeBlockBuffer ? decodeDataFromReader(reader, writeBlockBuffer, size) : 0;
	storage_log::debug("Decoded block len: {}"_f, decodedSize);

	FsWireStatus errCode = FsWireStatus::Ok;
	FILdata* fp = entryForFID(fileId);

	if (!writeBlockBuffer) {
		errCode = FsWireStatus::NotEnoughCore;
		size = 0;
	}
	else if (fp == nullptr || !fp->fileOpen) {
		errCode = FsWireStatus::NotEnabled;
	}
	if (writeBlockBuffer && (fp != nullptr) && fp->fileOpen) {
		// One request carrying the path, the address and the decoded bytes. The decode above happens
		// on every entry, which is why it must stay before this: a resumed handler re-parses and
		// re-decodes into the same buffer, and the request copies from it.
		if (!deluge::storage::pathOpPending()) {
			(void)deluge::storage::pathOpStartBlock(deluge::storage::PathOp::WriteAt, fp->fName.c_str(), addr,
			                                        writeBlockBuffer, decodedSize);
			return false;
		}
		auto outcome = deluge::storage::pathOpCollectBlock(nullptr, nullptr);
		if (!outcome.has_value()) {
			return false;
		}
		const uint32_t written = deluge::storage::pathOpResultValue();
		deluge::storage::pathOpClear();
		if (*outcome == deluge::io::Status::OK) {
			noteFileIdUse(fp);
			size = written;
			fp->fPosition = addr + written;
		}
		errCode = toWireStatus(*outcome);
	}
	startReply(jWriter, reader);
	jWriter.writeOpeningTag("^write", false, true);
	jWriter.writeAttribute("fid", fileId);
	jWriter.writeAttribute("addr", addr);
	jWriter.writeAttribute("size", size);
	jWriter.writeAttribute("err", static_cast<uint8_t>(errCode));
	jWriter.closeTag(true);

	sendMsg(from, jWriter);
	return true;
}

bool smSysex::updateTime(deluge::midi::GroupRef from, JsonDeserializer& reader) {
	char const* tagName;
	uint32_t date = 0;
	uint32_t time = 0;
	std::string path;

	reader.match('{');
	while (*(tagName = reader.readNextTagOrAttributeName())) {
		if (!strcmp(tagName, "path")) {
			reader.readTagOrAttributeValueString(path);
		}
		else if (!strcmp(tagName, "date")) {
			date = reader.readTagOrAttributeValueInt();
		}
		else if (!strcmp(tagName, "time")) {
			time = reader.readTagOrAttributeValueInt();
		}
		else {
			reader.exitTag();
		}
	}
	reader.match('}');

	FsWireStatus errCode;
	auto timestamp = timestampFromWireDateTime(date, time);
	if (!path.empty() && timestamp.has_value()) {
		if (!deluge::storage::pathOpPending()) {
			(void)deluge::storage::pathOpStart(deluge::storage::PathOp::SetTime, path.c_str(), nullptr, *timestamp);
			return false;
		}
		auto outcome = deluge::storage::pathOpCollect();
		if (!outcome.has_value()) {
			return false;
		}
		deluge::storage::pathOpClear();
		errCode = toWireStatus(*outcome);
	}
	else {
		// No I/O at all on this path, so nothing to wait for: reply immediately, as before.
		errCode = FsWireStatus::InvalidParameter;
	}
	startReply(jWriter, reader);
	jWriter.writeOpeningTag("^utime", false, true);
	jWriter.writeAttribute("err", static_cast<uint8_t>(errCode));
	jWriter.closeTag(true);
	sendMsg(from, jWriter);
	return true;
}

// A session ID or sid is a number used by clients to keep track of which messages belong to who.
void smSysex::assignSession(deluge::midi::GroupRef from, JsonDeserializer& reader) {
	char const* tagName;
	std::string tag;
	reader.match('{');
	while (*(tagName = reader.readNextTagOrAttributeName())) {
		if (!strcmp(tagName, "tag")) {
			reader.readTagOrAttributeValueString(tag);
		}
		else {
			reader.exitTag();
		}
	}
	reader.match('}');

	int sessionNum = 0;
	uint32_t minSeen = session_mono_counter;
	for (int i = 1; i <= MAX_SYSEX_SESSIONS; ++i) {
		if (sessionLRU_array[i] == 0) {
			sessionNum = i;
			break;
		}
		if (sessionLRU_array[i] < minSeen) {
			minSeen = sessionLRU_array[i];
			sessionNum = i;
		}
	}
	// Note the sessionNum as MRU to claim it.
	sessionLRU_array[sessionNum] = session_mono_counter++;

	startDirect(jWriter);
	jWriter.writeOpeningTag("^session", false, true);
	jWriter.writeAttribute("sid", sessionNum);
	jWriter.writeAttribute("tag", tag.c_str());
	jWriter.writeAttribute("midBase", sessionNum << SYSEX_SESSION_SHIFT);
	jWriter.writeAttribute("midMin", (sessionNum << SYSEX_SESSION_SHIFT) + 1);
	jWriter.writeAttribute("midMax", (sessionNum << SYSEX_SESSION_SHIFT) + SYSEX_MSGID_MAX);
	jWriter.closeTag(true);
	sendMsg(from, jWriter);
}

void smSysex::doPing(deluge::midi::GroupRef from, JsonDeserializer& reader) {
	startReply(jWriter, reader);
	jWriter.writeOpeningTag("^ping", false, true);
	jWriter.closeTag(true);
	sendMsg(from, jWriter);
}

uint32_t smSysex::decodeDataFromReader(JsonDeserializer& reader, uint8_t* dest, uint32_t destMax) {
	char zip = 0;
	if (!reader.readChar(&zip) || zip) // skip separator, fail if not there.
		return 0;
	uint32_t encodedSize = reader.bytesRemainingInBuffer() - 1; // don't count that 0xF7.
	const std::optional<std::size_t> amount = deluge::midi::seven_bit::unpack(
	    {dest, destMax}, {reinterpret_cast<const uint8_t*>(reader.GetCurrentAddressInBuffer()), encodedSize});
	return static_cast<uint32_t>(amount.value_or(0));
}

void smSysex::sysexReceived(deluge::midi::GroupRef from, uint8_t* data, int32_t len) {
	if (len < 3) {
		return;
	}

	SysExDataEntry& de = SysExQ.emplace_back(from, len);
	memcpy(de.data, data, len);
	// The job has no gap and no wake: a message sitting in the queue with nobody asking for a run would
	// never get one.
	deluge::runtime::appLoop.request(jobId);
}

// smSysex is a namespace (no instance state), so what little state the pump needs lives at file
// scope. processFrontSysEx() is the parse+handle+reply body; handleNextSysEx() is the per-tick
// trigger. processFrontSysEx() returns whether the front entry finished (and was popped), which is
// what handleNextSysEx() needs to tell "more queued behind the one just answered" apart from "this
// one is still in flight".
namespace smSysex {
bool processFrontSysEx();
}

void smSysex::handleNextSysEx() {

	if (SysExQ.empty()) {
		return;
	}
	if (deluge_storage_fs_busy()) {
		// Not refused for good: the back-off is on the card being busy, not on this request, so ask for
		// another run once that has had a chance to pass.
		deluge::runtime::appLoop.requestAt(jobId, deluge::runtime::nowUs() + 1000);
		return;
	}

	// Called DIRECTLY, on the interaction tier. Parsing and replying touch no card; each path operation
	// goes through the channel after boot, or runs inline before it -- see `smsysex_pending.h`.
	//
	// No single-flight guard is needed: a direct call cannot overlap itself. The pending path operation
	// is the single-flight state, and the front entry staying unpopped is what makes the next tick resume
	// the same request rather than start another.
	//
	// `sd_busy()` is a back-off while any filesystem operation is in flight anywhere, not what makes this
	// call safe: neither arm touches FatFS from this stack.
	const bool done = processFrontSysEx();
	if (SysExQ.empty()) {
		// Drained: nothing left to arm a run for.
		return;
	}
	if (done) {
		// The front entry answered and was popped, and another is waiting behind it: drain it too, one
		// message per run, rather than making it wait for the next wake.
		deluge::runtime::appLoop.request(jobId);
	}
	else {
		// The front entry waits on a channel, so it stays queued and is re-parsed on the run the channel's
		// answer wakes (DELUGE_WAKE_STORAGE). The wait's stall bound is when it gives up if no answer comes.
		uint64_t deadline = std::min(deluge::storage::pathOpDeadlineUs(), dirOpenWait.deadlineUs());
		if (deadline == deluge::runtime::kNever) {
			// Every handler that returns "not done" waits on one of the two above; one that did not would never
			// run again, so it is polled instead.
			deadline = deluge::runtime::nowUs() + 1000;
		}
		deluge::runtime::appLoop.requestAt(jobId, deadline);
	}
}

bool smSysex::processFrontSysEx() {

	SysExDataEntry& de = SysExQ.front();

	char const* tagName;
	uint8_t msgSeqNum = de.data[1];
	noteSessionIdUse(msgSeqNum);
	JsonDeserializer parser(de.data + 2, de.len - 2);
	parser.setReplySeqNum(msgSeqNum);

	// `done` is false only while a handler has a path operation in flight. Every other handler finishes
	// within its tick.
	bool done = true;

	parser.match('{');
	while (*(tagName = parser.readNextTagOrAttributeName())) {
		if (!strcmp(tagName, "open")) {
			done = openFile(de.from, parser);
			goto finished;
		}
		else if (!strcmp(tagName, "close")) {
			done = closeFile(de.from, parser);
			goto finished;
		}
		else if (!strcmp(tagName, "dir")) {
			done = getDirEntries(de.from, parser);
			goto finished;
		}
		else if (!strcmp(tagName, "read")) {
			done = readBlock(de.from, parser);
			goto finished;
		}
		else if (!strcmp(tagName, "write")) {
			done = writeBlock(de.from, parser);
			goto finished; // Already skipped end.
		}
		else if (!strcmp(tagName, "delete")) {
			done = deleteFile(de.from, parser);
			goto finished;
		}
		else if (!strcmp(tagName, "mkdir")) {
			done = createDirectory(de.from, parser);
			goto finished;
		}
		else if (!strcmp(tagName, "rename")) {
			done = rename(de.from, parser);
			goto finished;
		}
		else if (!strcmp(tagName, "copy")) {
			done = copyFile(de.from, parser);
			goto finished;
		}
		else if (!strcmp(tagName, "move")) {
			done = moveFile(de.from, parser);
			goto finished;
		}
		else if (!strcmp(tagName, "utime")) {
			done = updateTime(de.from, parser);
			goto finished;
		}
		else if (!strcmp(tagName, "session")) {
			assignSession(de.from, parser);
			goto finished;
		}
		else if (!strcmp(tagName, "ping")) {
			doPing(de.from, parser);
			goto finished;
		}
		parser.exitTag();
	}
finished:
	// Popped only when the handler says so. Leaving the entry in place is what makes the next tick
	// re-enter this same request -- it re-parses the unchanged bytes and finds its pending operation.
	if (done) {
		SysExQ.pop_front();
	}
	return done;
}

// Helper function to parse file operation parameters
bool smSysex::parseFileOpParams(JsonDeserializer& reader, FileOpParams& params) {
	char const* tagName;
	reader.match('{');
	while (*(tagName = reader.readNextTagOrAttributeName())) {
		if (!strcmp(tagName, "from")) {
			reader.readTagOrAttributeValueString(params.fromName);
		}
		else if (!strcmp(tagName, "to")) {
			reader.readTagOrAttributeValueString(params.toName);
		}
		else if (!strcmp(tagName, "date")) {
			params.date = reader.readTagOrAttributeValueInt();
		}
		else if (!strcmp(tagName, "time")) {
			params.time = reader.readTagOrAttributeValueInt();
		}
		else {
			reader.exitTag();
		}
	}
	reader.match('}');

	return !params.fromName.empty() && !params.toName.empty();
}

/// Copy `from` to `to`, and stamp the result if a timestamp was supplied.
///
/// Two operations in sequence, so callers drive it with `pathOpStage`. `PathOp::Copy` is one request,
/// and the read/write loop runs in Rust; the copy creates its destination's parent itself, so no
/// separate retry for a missing path is needed.
///
/// @return true when finished, with `*outCode` set; false while an operation is still in flight.
bool smSysex::performFileCopy(const FileOpParams& params, FsWireStatus* outCode) {
	if (!deluge::storage::pathOpPending()) {
		(void)deluge::storage::pathOpStart(deluge::storage::PathOp::Copy, params.getFromPath(), params.getToPath(), {});
		deluge::storage::pathOpSetStage(0);
		return false;
	}
	auto outcome = deluge::storage::pathOpCollect();
	if (!outcome.has_value()) {
		return false;
	}
	const uint8_t stage = deluge::storage::pathOpStage();
	deluge::storage::pathOpClear();

	if (stage == 0 && *outcome == deluge::io::Status::OK && params.hasTimestamp()) {
		auto timestamp = timestampFromWireDateTime(params.date, params.time);
		if (timestamp.has_value()) {
			(void)deluge::storage::pathOpStart(deluge::storage::PathOp::SetTime, params.getToPath(), nullptr,
			                                   *timestamp);
			deluge::storage::pathOpSetStage(1);
			return false;
		}
	}
	*outCode = toWireStatus(*outcome);
	return true;
}

bool smSysex::copyFile(deluge::midi::GroupRef from, JsonDeserializer& reader) {
	FileOpParams params;

	if (!parseFileOpParams(reader, params)) {
		return true;
	}

	FsWireStatus errCode = FsWireStatus::Ok;
	if (!performFileCopy(params, &errCode)) {
		return false;
	}

	startReply(jWriter, reader);
	jWriter.writeOpeningTag("^copy", false, true);
	jWriter.writeAttribute("from", params.getFromPath());
	jWriter.writeAttribute("to", params.getToPath());
	jWriter.writeAttribute("err", static_cast<uint8_t>(errCode));
	jWriter.closeTag(true);
	sendMsg(from, jWriter);
	return true;
}

bool smSysex::moveFile(deluge::midi::GroupRef from, JsonDeserializer& reader) {
	FileOpParams params;

	if (!parseFileOpParams(reader, params)) {
		return true;
	}

	storage_log::debug("sysex move {} to {}"_f, deluge::site::capped<56>(pathEnd(params.fromName, 56)),
	                   deluge::site::capped<56>(pathEnd(params.toName, 56)));

	// A sequence, so it uses the stage the way createDirectory does:
	//   0  rename, which works when source and destination share a filesystem
	//   1  the rename's timestamp, when one was supplied
	//   2  the copy fallback, for a rename that could not be done
	//   3  the copy's source unlink -- a move is only done when the source is gone
	//   4  cleaning up the destination when that unlink failed, so a failed move leaves nothing behind
	static FsWireStatus errCode = FsWireStatus::Ok;
	static FsWireStatus deleteResult = FsWireStatus::Ok;

	if (!deluge::storage::pathOpPending()) {
		(void)deluge::storage::pathOpStart(deluge::storage::PathOp::Rename, params.getFromPath(), params.getToPath(),
		                                   {});
		deluge::storage::pathOpSetStage(0);
		return false;
	}
	auto outcome = deluge::storage::pathOpCollect();
	if (!outcome.has_value()) {
		return false;
	}
	const uint8_t stage = deluge::storage::pathOpStage();
	deluge::storage::pathOpClear();

	switch (stage) {
	case 0:
		errCode = toWireStatus(*outcome);
		if (*outcome == deluge::io::Status::OK) {
			// Rename was successful, set timestamp if provided
			if (params.hasTimestamp()) {
				auto timestamp = timestampFromWireDateTime(params.date, params.time);
				if (timestamp.has_value()) {
					(void)deluge::storage::pathOpStart(deluge::storage::PathOp::SetTime, params.getToPath(), nullptr,
					                                   *timestamp);
					deluge::storage::pathOpSetStage(1);
					return false;
				}
			}
			break; // renamed, nothing further
		}
		// The rename could not be done -- across filesystems, or with the destination's path missing.
		// Fall back to copy-then-delete. The copy creates the destination's parent itself, so no
		// separate retry is needed.
		(void)deluge::storage::pathOpStart(deluge::storage::PathOp::Copy, params.getFromPath(), params.getToPath(), {});
		deluge::storage::pathOpSetStage(2);
		return false;

	case 1:
		// The rename's timestamp; its failure does not unmake the move.
		break;

	case 2:
		errCode = toWireStatus(*outcome);
		if (*outcome != deluge::io::Status::OK) {
			break; // the copy failed; nothing to clean up, since the destination was never written
		}
		// If copy was successful, delete the source file
		(void)deluge::storage::pathOpStart(deluge::storage::PathOp::Unlink, params.getFromPath(), nullptr, {});
		deluge::storage::pathOpSetStage(3);
		return false;

	case 3:
		// For move operation, both copy and delete must succeed
		if (*outcome != deluge::io::Status::OK) {
			deleteResult = toWireStatus(*outcome);
			storage_log::warn("Move: copy succeeded but delete failed: {}"_f, static_cast<uint8_t>(deleteResult));
			// Clean up the destination file since move failed
			(void)deluge::storage::pathOpStart(deluge::storage::PathOp::Unlink, params.getToPath(), nullptr, {});
			deluge::storage::pathOpSetStage(4);
			return false;
		}
		break;

	case 4:
		// The cleanup's own outcome is deliberately discarded; `errCode` reports the DELETE that
		// failed.
		errCode = deleteResult;
		break;

	default:
		break;
	}

	startReply(jWriter, reader);
	jWriter.writeOpeningTag("^move", false, true);
	jWriter.writeAttribute("from", params.getFromPath());
	jWriter.writeAttribute("to", params.getToPath());
	jWriter.writeAttribute("err", static_cast<uint8_t>(errCode));
	jWriter.closeTag(true);
	sendMsg(from, jWriter);
	return true;
}
