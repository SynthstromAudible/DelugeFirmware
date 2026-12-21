/*
 * Copyright © 2014-2023 Synthstrom Audible Limited
 *
 * This file is part of The Synthstrom Audible Deluge Firmware.
 *
 * The Synthstrom Audible Deluge Firmware is free software: you can redistribute it and/or modify it under the
 * terms of the GNU General Public License as published by the Free Software Foundation,
 * either version 3 of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY;
 * without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along with this program.
 * If not, see <https://www.gnu.org/licenses/>.
 */

#include "storage/storage_manager.h"
#include "arp/params.h"
#include "board_config.h"
#include "definitions_cxx.hpp"
#include "io/file.hpp"
#include "libdeluge/block_device.h"
#include "libdeluge/file_io.h"
#include "libdeluge/types.h"
#include "memory/general_memory_allocator.h"
#include "memory/heaps.h"
#include "model/clip/instrument_clip.h"
#include "model/drum/gate_drum.h"
#include "model/drum/midi_drum.h"
#include "model/edits/setting_edit.h"
#include "model/fx/chain_params.h"
#include "model/instrument/cv_instrument.h"
#include "model/instrument/kit.h"
#include "model/instrument/midi_instrument.h"
#include "model/instrument/non_audio_instrument.h"
#include "model/project_bridge/param_held.h"
#include "model/song/song.h"
#include "modulation/midi/midi_param_collection.h"
#include "processing/engines/audio_engine.h"
#include "processing/sound/sound_drum.h"
#include "processing/sound/sound_instrument.h"
#include "project/lane_write_scope.h"
#include "serialization/firmware_version.h"
#include "storage/audio/audio_file_manager.h"
#include "storage/document_format.h"
#include "storage/tree_document.h"
#include "storage/value_tree_deserializer.h"
#include "util/exceptions.h"
#include "util/notify.h"

#include "etl/string.h"
#include "serialization/release_version.h"
#include "util/functions.h"
#include <cstddef>
import std.compat;
#include "storage/storage_log.h"
#include <string.h>

using namespace deluge::log::literals;
using deluge::storage::storage_log;

// Transitional, removed by B: the legacy load and save hand documents over as Value trees until B.

extern "C" {}

FirmwareVersion song_firmware_version = current_firmware_version();
PLACE_SDRAM_BSS XMLSerializer smSerializer;
PLACE_SDRAM_BSS XMLDeserializer smDeserializer;
PLACE_SDRAM_BSS JsonSerializer smJsonSerializer;
PLACE_SDRAM_BSS JsonDeserializer smJsonDeserializer;
FileDeserializer* activeDeserializer = &smDeserializer;

namespace {
Serializer* activeWriter = &smSerializer;
} // namespace

Serializer& GetSerializer() {
	return *activeWriter;
}

Serializer& serializerFor(deluge::storage::DocumentFormat format) {
	if (format == deluge::storage::DocumentFormat::JSON) {
		return smJsonSerializer;
	}
	return smSerializer;
}

FileWriter& fileWriterFor(deluge::storage::DocumentFormat format) {
	if (format == deluge::storage::DocumentFormat::JSON) {
		return smJsonSerializer;
	}
	return smSerializer;
}

ActiveWriterScope::ActiveWriterScope(Serializer& writer) : previous_(activeWriter) {
	activeWriter = &writer;
}

ActiveWriterScope::~ActiveWriterScope() {
	activeWriter = previous_;
}

extern void initialiseConditions();
extern void songLoaded(Song* song);

Error StorageManager::checkSpaceOnCard() {
	uint32_t freeClusters = 0;
	uint32_t totalClusters = 0;
	// Best-effort: if the query can't run (unmounted, or any other failure status), don't
	// spuriously report the card full — treat it as space available.
	if (deluge_efatfs_stats(&freeClusters, &totalClusters) != DELUGE_OK) {
		return Error::NONE;
	}
	storage_log::debug("free clusters:  {}"_f, freeClusters);
	return freeClusters ? Error::NONE : Error::SD_CARD_FULL;
}

// Creates folders and subfolders as needed!
std::expected<deluge::io::File, Error> StorageManager::createFile(char const* filePath, bool mayOverwrite) {

	Error error = initSD();
	if (error != Error::NONE) {
		return std::unexpected(error);
	}

	error = checkSpaceOnCard();
	if (error != Error::NONE) {
		return std::unexpected(error);
	}

	DelugeFileOpenMode mode = mayOverwrite ? DELUGE_FILE_WRITE_CREATE : DELUGE_FILE_WRITE_CREATE_NEW;

	bool triedCreatingFolder = false;

tryAgain:
	auto opened = deluge::io::File::open(filePath, mode);
	if (!opened) {

processError:
		// If folder doesn't exist, try creating it - once only
		if (opened.error() == deluge::io::Status::NOT_FOUND) {
			if (triedCreatingFolder) {
				return std::unexpected(Error::FOLDER_DOESNT_EXIST);
			}
			triedCreatingFolder = true;

			std::string folderPath;
			folderPath = filePath;

			// Get just the folder path
cutFolderPathAndTryCreating:
			char const* folderPathChars = folderPath.c_str();
			char const* slashAddr = strrchr(folderPathChars, '/');
			if (!slashAddr) {
				return std::unexpected(Error::UNSPECIFIED); // Shouldn't happen
			}
			int32_t slashPos = slashAddr - folderPathChars;

			folderPath.resize(slashPos);

			// Try making the folder
			auto made_dir = deluge::io::mkdir(folderPath.c_str());
			if (made_dir) {
				goto tryAgain;
			}
			// If that folder couldn't be created because its parent folder didn't exist...
			else if (made_dir.error() == deluge::io::Status::NOT_FOUND) {
				triedCreatingFolder = false;      // Let it do multiple tries again
				goto cutFolderPathAndTryCreating; // Go and try creating the parent folder
			}
			else {
				goto processError;
			}
		}

		// The file already exists and mayOverwrite was false.
		else if (opened.error() == deluge::io::Status::EXISTS) {
			return std::unexpected(Error::FILE_ALREADY_EXISTS);
		}

		// Otherwise, just return the appropriate error.
		else {
			error = delugeStatusToError(deluge::io::to_deluge_status(opened.error()));
			if (error == Error::SD_CARD) {
				error = Error::WRITE_FAIL; // Get a bit more specific if we only got the most general error.
			}
			return std::unexpected(error);
		}
	}

	return std::move(opened.value());
}

Error StorageManager::createXMLFile(char const* filePath, XMLSerializer& writer, bool mayOverwrite,
                                    bool displayErrors) {
	auto created = createFile(filePath, mayOverwrite);
	writer.reset();
	if (!created) {
		if (displayErrors) {
			deluge::base::notify::notice_clear_working();
			deluge::base::notify::notice(created.error());
		}
		return created.error();
	}
	writer.file = std::move(created.value());
	writer.reset();
	writer.write(kXmlDocumentHead);
	return Error::NONE;
}

Error StorageManager::createJsonFile(char const* filePath, JsonSerializer& writer, bool mayOverwrite,
                                     bool displayErrors) {
	auto created = createFile(filePath, mayOverwrite);
	writer.reset();
	if (!created) {
		if (displayErrors) {
			deluge::base::notify::notice_clear_working();
			deluge::base::notify::notice(created.error());
		}
		return created.error();
	}
	writer.file = std::move(created.value());
	writer.reset();
	return Error::NONE;
}

// Existence check routed through the deluge::io::File port (efatfs when active, else C-FatFS via the
// selector in file.cpp) - opening for read and letting RAII close it is the FS-agnostic way to ask
// "does this path exist" without reaching for a raw f_stat/f_open.
std::expected<bool, deluge::io::Status> StorageManager::fileExists(char const* pathName) {
	if (Error error = initSD(); error != Error::NONE) {
		// The card is not usable, so existence is unknowable -- NOT absent.
		return std::unexpected{deluge::io::Status::NO_FILESYSTEM};
	}

	return deluge::io::presence_from_open(deluge::io::File::open(pathName, DELUGE_FILE_READ));
}

// Gets ready to access SD card.
// You should call this before you're gonna do any accessing - otherwise any errors won't reflect if there's in fact
// just no card inserted.
Error StorageManager::initSD() {

	// If there's no card present, we're in trouble - check this first, before touching the
	// filesystem, so callers get SD_CARD_NOT_PRESENT (not a generic mount failure) when the card
	// is simply absent. This is the BSP's card-detect line, not a FatFS/efatfs concept.
	if (!deluge_block_ready(deluge_block_sd_unit())) {
		return Error::SD_CARD_NOT_PRESENT;
	}

	if (deluge_efatfs_mount() != DELUGE_OK) {
		return Error::SD_CARD;
	}
	// The transition is decided by the shared counter, not by watching our own call: sampling a local
	// `wasMounted` around this call alone would only find the edge while this is the ONLY thing that
	// mounts, and the directory channel's driver mounts too, on the storage tier, because mounting is
	// card I/O and its caller is on the interaction tier. Every caller of initSD() is somewhere the
	// work can run, hence true.
	noticeCardMount();
	return Error::NONE;
}

namespace {
/// How many mount edges have been acted on. See StorageManager::cardMountNotices().
uint32_t g_cardMountNotices = 0;
} // namespace

uint32_t StorageManager::cardMountNotices() {
	return g_cardMountNotices;
}

void StorageManager::noticeCardMount() {
	// Static rather than a member: the counter is a property of the one filesystem, and every caller
	// is asking the same question about it.
	static uint32_t lastSeenMountGeneration = 0;
	// Seeded from the current value the first time, so a device that boots with the card already
	// mounted does not fire a spurious "the card changed" on its first listing.
	static bool seeded = false;
	const uint32_t generation = deluge_efatfs_mount_generation();
	if (!seeded) {
		seeded = true;
		lastSeenMountGeneration = generation;
		return;
	}
	if (generation == lastSeenMountGeneration) {
		return;
	}
	// Taken BEFORE the work, so a second caller arriving while it is queued does not queue it twice.
	lastSeenMountGeneration = generation;
	g_cardMountNotices++;
	// Runs wherever the caller stands: firstCardRead() -> cardReinserted() now ARMS a walk that checks
	// one resident per tick through the byte channel, so there is no blocking pass to hand anywhere.
	audioFileManager.firstCardRead();
}

bool StorageManager::checkSDPresent() {
	bool present = deluge_block_ready(deluge_block_sd_unit());
	return present;
}

bool StorageManager::checkSDInitialized() {
	return deluge_block_ready(deluge_block_sd_unit());
}

void StorageManager::instrumentDocumentTags(OutputType outputType, char const** firstTagName, char const** altTagName) {
	*altTagName = "";
	if (outputType == OutputType::SYNTH) {
		*firstTagName = "sound";
		*altTagName = "synth"; // Compatibility with old xml files
	}
	else if (outputType == OutputType::MIDI_OUT) {
		*firstTagName = "midi";
	}
	else {
		*firstTagName = "kit";
	}
}

Error StorageManager::parseInstrumentDocument(deluge::storage::TreeDocument& document, Song* song, InstrumentClip* clip,
                                              OutputType outputType, bool mayReadSamplesFromFiles,
                                              Instrument** getInstrument, std::string* name, std::string* dirPath) {
	AudioEngine::logAction("loadInstrumentFromFile");
	Instrument* newInstrument = createNewInstrument(outputType);

	if (!newInstrument) {
		storage_log::warn("Allocating instrument file failed -  {}"_f, name->c_str());
		return Error::INSUFFICIENT_RAM;
	}

	document.reader().match('{'); // into the instrument's object: needed for JSON, a no-op in XML
	Error error = Error::NONE;
	try {
		// A preset's sets hold automation as far as a sequence goes, as the song's do
		error = newInstrument->readFromFile(document.reader(), song, clip, kMaxSequenceLength);
	} catch (deluge::exception) {
		// operator new throws when memory runs out as the read grows a list (a kit's drums, their records): the read
		// failed, and its instrument is deleted below (main #4996)
		error = Error::INSUFFICIENT_RAM;
	}

	// If that somehow didn't work...
	if (error != Error::NONE) {
		storage_log::warn("reading instrument file failed -  {}"_f, name->c_str());

deleteInstrumentAndGetOut:
		storage_log::debug("abandoning load -  {}"_f, name->c_str());
		newInstrument->deleteBackedUpParamManagers(song);
		void* toDealloc = dynamic_cast<void*>(newInstrument); // the allocation's start, not the Instrument base
		newInstrument->~Instrument();
		delugeDealloc(toDealloc);

		return error;
	}

	// Check that a ParamManager was actually loaded for the Instrument, cos if not, that'd spell havoc
	if (!deluge::bridge::held_params(*newInstrument, nullptr)) {

		if (outputType == OutputType::MIDI_OUT) {
			// midi instruments make the param manager later
		}
		else {
paramManagersMissing:
			storage_log::warn("creating param manager failed -  {}"_f, name->c_str());
			error = Error::FILE_CORRUPTED;
			goto deleteInstrumentAndGetOut;
		}
	}

	// For Kits, ensure that every audio Drum has a ParamManager somewhere
	if (newInstrument->type == OutputType::KIT) {
		Kit* kit = (Kit*)newInstrument;
		for (Drum* thisDrum : kit->drums()) {
			if (thisDrum->type == DrumType::SOUND) {
				SoundDrum* soundDrum = (SoundDrum*)thisDrum;

				// If no backedUpParamManager...
				if (!deluge::bridge::held_params(soundDrum, NULL)) {
					goto paramManagersMissing;
				}
			}
		}
	}

	newInstrument->setName(*name);
	newInstrument->setDirPath(*dirPath);
	newInstrument->mightExistOnCard = true;
	newInstrument->loadAllAudioFiles(mayReadSamplesFromFiles); // Needs name, directory and slots set first, above.

	*getInstrument = newInstrument;
	return Error::NONE;
}

Error StorageManager::parseMidiDeviceDefinitionDocument(deluge::storage::TreeDocument& document,
                                                        MIDIInstrument* midiInstrument, std::string* fileName,
                                                        bool updateFileName) {
	const deluge::project::DefaultWriteScope record_scope{deluge::project::LaneWrite::Load}; // a read
	AudioEngine::logAction("readMidiDeviceDefinitionFile");

	Error error = midiInstrument->readDeviceDefinitionFile(document.reader());
	// The definition's labels and hide flag are the track's record's too.
	if (error == Error::NONE) {
		midiInstrument->seedDocOutputIdentity();
	}

	// If that somehow didn't work...
	if (error != Error::NONE) {
		storage_log::warn("reading midi device definition file failed -  {}"_f,
		                  getFileNameFromEndOfPath(fileName->c_str()));
		return error;
	}
	else if (updateFileName) {
		// The record must hold the RESOLVED path this call computed, not just the native cache.
		deluge::edits::trackSettingFor(*midiInstrument, "deviceDefinitionFileName",
		                               deluge::serialization::Value::make_text(std::string{fileName->c_str()}));
	}

	return Error::NONE;
}

Error StorageManager::openFavouriteFile(char const* path) {

	AudioEngine::logAction("openFavouriteFile");
	char const* firstTagName = "favourites";
	char const* altTagName = "";

	Error error = openDocumentSynchronously(path, firstTagName, altTagName);
	return error;
}

// Returns error status
/**
 * Special function to read a synth preset into a sound drum
 */
Error StorageManager::parseSynthDrumDocument(deluge::storage::TreeDocument& document, Song* song, InstrumentClip* clip,
                                             SoundDrum** getInstrument) {
	SoundDrum* newDrum = (SoundDrum*)createNewDrum(DrumType::SOUND);
	if (!newDrum) {
		return Error::INSUFFICIENT_RAM;
	}

	AudioEngine::logAction("loadInstrumentFromFile");

	document.reader().match('{'); // into the preset's object: needed for JSON, a no-op in XML
	Error error = Error::NONE;
	try {
		error = newDrum->readFromFile(document.reader(), song, clip, kMaxSequenceLength);
	} catch (deluge::exception) {
		// operator new throws when memory runs out as the read grows a list: the read failed, and its drum is deleted
		// below (main #4996)
		error = Error::INSUFFICIENT_RAM;
	}

	// If that somehow didn't work...
	if (error != Error::NONE) {
		// readFromFile() may already have backed up a ParamManager keyed by this drum
		deluge::bridge::drop_held_params(newDrum);
		void* toDealloc = static_cast<void*>(newDrum);
		newDrum->~SoundDrum();
		deluge::memory::dealloc(toDealloc);
		return error;
	}
	// The caller owns whatever drum this replaces - it may still be referenced by NoteRows in several Clips, so it's up
	// to the caller to move those over before deleting it
	*getInstrument = newDrum;
	return error;
}

Instrument* StorageManager::createNewInstrument(OutputType newOutputType, ParamManager* paramManager) {

	uint32_t instrumentSize;

	if (newOutputType == OutputType::SYNTH) {
		instrumentSize = sizeof(SoundInstrument);
	}

	else if (newOutputType == OutputType::MIDI_OUT) {
		instrumentSize = sizeof(MIDIInstrument);
	}

	// Kit
	else {
		instrumentSize = sizeof(Kit);
	}

	void* instrumentMemory = deluge::memory::alloc_fast(instrumentSize);
	if (!instrumentMemory) {
		return nullptr;
	}

	Instrument* newInstrument = nullptr;

	Error error;

	// A constructor's own reserves (the arpeggiator's notes, the voice pool) throw when memory runs out: the
	// instrument is not made, as when its own allocation fails (main #4996)
	try {
		// Synth
		if (newOutputType == OutputType::SYNTH) {
			if (paramManager) {
				error = paramManager->setupWithPatching();
				if (error != Error::NONE) {
paramManagerSetupError:
					delugeDealloc(instrumentMemory);
					return nullptr;
				}
				Sound::initParams(paramManager);
			}
			newInstrument = new (instrumentMemory) SoundInstrument();
		}

		else if (newOutputType == OutputType::MIDI_OUT) {
			newInstrument = new (instrumentMemory) MIDIInstrument();
		}

		// Kit
		else {
			if (paramManager) {
				error = paramManager->setupUnpatched(deluge::arp::Owner::KIT);
				if (error != Error::NONE) {
					goto paramManagerSetupError;
				}

				deluge::model::initGlobalParams(paramManager);
			}
			newInstrument = new (instrumentMemory) Kit();
		}
	} catch (deluge::exception) {
		delugeDealloc(instrumentMemory);
		return nullptr;
	}

	return newInstrument;
}

Instrument* StorageManager::createNewNonAudioInstrument(OutputType outputType, int32_t slot, int32_t subSlot) {
	int32_t size = (outputType == OutputType::MIDI_OUT) ? sizeof(MIDIInstrument) : sizeof(CVInstrument);
	// Paul: Might make sense to put these into Internal?
	void* instrumentMemory = deluge::memory::alloc_sdram(size);
	if (!instrumentMemory) { // RAM fail
		return nullptr;
	}

	NonAudioInstrument* newInstrument;

	if (outputType == OutputType::MIDI_OUT) {
		newInstrument = new (instrumentMemory) MIDIInstrument();
		((MIDIInstrument*)newInstrument)->channelSuffix = subSlot;
	}
	else {
		newInstrument = new (instrumentMemory) CVInstrument();
	}
	newInstrument->setChannel(slot);

	return newInstrument;
}

Drum* StorageManager::createNewDrum(DrumType drumType) {
	int32_t memorySize;
	if (drumType == DrumType::SOUND) {
		memorySize = sizeof(SoundDrum);
	}
	else if (drumType == DrumType::MIDI) {
		memorySize = sizeof(MIDIDrum);
	}
	else if (drumType == DrumType::GATE) {
		memorySize = sizeof(GateDrum);
	}

	void* drumMemory = deluge::memory::alloc_fast(memorySize);
	if (!drumMemory) {
		return nullptr;
	}

	Drum* newDrum = nullptr;
	// A constructor's own reserves throw when memory runs out: the drum is not made (main #4996)
	try {
		if (drumType == DrumType::SOUND)
			newDrum = new (drumMemory) SoundDrum();
		else if (drumType == DrumType::MIDI)
			newDrum = new (drumMemory) MIDIDrum();
		else if (drumType == DrumType::GATE)
			newDrum = new (drumMemory) GateDrum();
	} catch (deluge::exception) {
		deluge::memory::dealloc(drumMemory);
		return nullptr;
	}

	return newDrum;
}

StorageManager::StagedOpen StorageManager::openDocumentStagedTree(char const* path, char const* firstTagName,
                                                                  char const* altTagName, StagingState* state,
                                                                  deluge::storage::TreeDocument& document) {
	AudioEngine::logAction("openDocumentStagedTree");
	const StagedOpen staged = stageDocument(path, state);
	if (staged != StagedOpen::Opened) {
		return staged;
	}
	const Error error = document.open(std::span<const uint8_t>(state->buffer, state->size), documentIsJson(path),
	                                  firstTagName, altTagName);
	// The tree holds its own copies.
	releaseStaging(state);
	return (error == Error::NONE) ? StagedOpen::Opened : StagedOpen::Failed;
}

Error StorageManager::openDocumentTreeSynchronously(char const* path, char const* firstTagName, char const* altTagName,
                                                    deluge::storage::TreeDocument& document) {
	AudioEngine::logAction("openDocumentTreeSynchronously");
	StagingState staging{};
	const Error staged = readWholeFileSynchronously(path, &staging);
	if (staged != Error::NONE) {
		return staged;
	}
	const Error error = document.open(std::span<const uint8_t>(staging.buffer, staging.size), documentIsJson(path),
	                                  firstTagName, altTagName);
	// The tree holds its own copies.
	releaseStaging(&staging);
	return (error == Error::NONE) ? Error::NONE : Error::FILE_CORRUPTED;
}

bool StorageManager::buildPathToFile(const char* fileName) {

	etl::string<255> s_container;
	s_container.append(fileName);
	char* s = s_container.data();
	int i = strlen(s);

	while (i > 0 && s[i - 1] != '/') // Find decomposition point
		i--;

	if (i > 0) // Move to '/'
		i--;

	if (i > 0) {
		s[i] = 0; // replace '/' with NUL

		auto res = deluge::io::mkdir(s);

		if (!res.has_value() && res.error() == deluge::io::Status::NOT_FOUND) {
			// try the next folder in the path
			if (buildPathToFile(s)) {
				// if that worked, try again
				res = deluge::io::mkdir(s);
			}
		}

		if (res.has_value() || res.error() == deluge::io::Status::EXISTS)
			return true;
	}
	return false;
}

FileWriter::FileWriter() {
	bufferSize = 32768;
	writeClusterBufferBase = static_cast<char*>(deluge::memory::alloc_sdram(bufferSize + CACHE_LINE_SIZE * 2));
	writeClusterBuffer = writeClusterBufferBase ? writeClusterBufferBase + CACHE_LINE_SIZE : nullptr;
}

FileWriter::FileWriter(bool inMem) : FileWriter() {
	memoryBased = true;
}

FileWriter::~FileWriter() {
	// The BASE, not the buffer. They differ by CACHE_LINE_SIZE, and handing back the offset pointer
	// gives the allocator an address it never issued -- the host's own mock_storage.cpp records libc
	// rejecting exactly that shape ("free(): invalid size") for this class's reader twin.
	deluge::memory::dealloc(writeClusterBufferBase);
}

bool FileWriter::growWriteBuffer() {
	// Doubling, because a document's size is not known until it has been written. Counting it first
	// would do the whole serialisation twice to learn what the buffer can simply discover.
	const uint32_t grown = bufferSize * 2;
	auto* next = static_cast<char*>(deluge::memory::alloc_sdram(grown + CACHE_LINE_SIZE * 2));
	if (next == nullptr) {
		// alloc_sdram EVICTS before it fails, so this means eviction ran and still could not find a
		// contiguous block. The caller turns it into a failed save -- never a short one.
		return false;
	}
	memcpy(next + CACHE_LINE_SIZE, writeClusterBuffer, fileWriteBufferCurrentPos);
	deluge::memory::dealloc(writeClusterBufferBase);
	writeClusterBufferBase = next;
	writeClusterBuffer = next + CACHE_LINE_SIZE;
	bufferSize = grown;
	return true;
}

int32_t FileWriter::bytesWritten() {
	return fileTotalBytesWritten + fileWriteBufferCurrentPos;
}

void FileWriter::resetWriter() {
	fileWriteBufferCurrentPos = 0;
	fileTotalBytesWritten = 0;
	fileAccessFailedDuringWrite = false;
}

bool FileWriter::closeWriter() {
	if (memoryBased) {
		if (writeClusterBuffer && fileWriteBufferCurrentPos < bufferSize) {
			writeClusterBuffer[fileWriteBufferCurrentPos] = 0;
			return true;
		}
		else {
			return false;
		}
	}
	auto result = file->close();
	file.reset();
	return result.has_value();
}

void FileWriter::writeBlock(uint8_t* block, uint32_t size) {
	for (uint32_t ix = 0; ix < size; ++ix) {
		writeByte(block[ix]);
	}
}

void FileWriter::writeByte(int8_t b) {

	if (!writeClusterBuffer) {
		fileAccessFailedDuringWrite = true;
		return;
	}

	if (fileWriteBufferCurrentPos == bufferSize) {
		if (memoryBased) {
			// GROW rather than refuse. A memory-backed document has nowhere to flush to, so the buffer
			// IS the document -- and a kit outgrows the size this one starts at.
			//
			// Failing to grow is still a FAILURE and never a short document: a truncated preset parses
			// as a smaller one, which is the quiet corruption this whole class exists to avoid.
			if (!growWriteBuffer()) {
				fileAccessFailedDuringWrite = true;
				return;
			}
			// Fall through and store the byte: the position is unchanged and now sits inside the
			// grown buffer. Returning here instead would drop one byte in every bufferSize, which is
			// precisely the silent truncation the paragraph above refuses to allow.
		}
		else {
			if (!fileAccessFailedDuringWrite) {
				Error error = writeBufferToFile();
				if (error != Error::NONE) {
					fileAccessFailedDuringWrite = true;
					return;
				}
			}
			fileWriteBufferCurrentPos = 0;
		}
	}

	writeClusterBuffer[fileWriteBufferCurrentPos] = b;
	fileWriteBufferCurrentPos++;
}
void FileWriter::writeChars(char const* output) {
	while (*output) {
		writeByte(*output);
		output++;
	}
}

Error FileWriter::writeBufferToFile() {
	if (!writeClusterBuffer) {
		return Error::INSUFFICIENT_RAM;
	}
	auto written = file->write(
	    std::span<const std::byte>(reinterpret_cast<const std::byte*>(writeClusterBuffer), fileWriteBufferCurrentPos));
	if (!written || *written != fileWriteBufferCurrentPos) {
		return Error::SD_CARD;
	}

	fileTotalBytesWritten += fileWriteBufferCurrentPos;

	return Error::NONE;
}

// Returns Error::WRITE_FAIL on any error, including errors while writing
Error FileWriter::closeAfterWriting(char const* path, char const* beginningString, char const* endString) {

	if (fileAccessFailedDuringWrite) {
		return Error::WRITE_FAIL; // Calling close if this is false might be dangerous - if access has failed, we
		                          // don't want it to flush any data to the card or anything
	}
	if (memoryBased)
		return Error::NONE;

	if ((beginningString || endString) && !path) {
		return Error::WRITE_FAIL; // Can't verify beginning/end strings without reopening by path.
	}

	Error error = writeBufferToFile();
	if (error != Error::NONE) {
		return Error::WRITE_FAIL;
	}

	// Check size while the file is still open in write mode - deluge::io::File has no way to query a
	// closed handle's last-known size.
	auto size = file->size();
	if (!size || *size != fileTotalBytesWritten) {
		return Error::WRITE_FAIL;
	}

	bool result = closeWriter();
	if (!result) {
		return Error::WRITE_FAIL;
	}

	// Read-back verification needs a path to reopen the file
	if (!path) {
		return Error::NONE;
	}

	auto opened = deluge::io::File::open(path, DELUGE_FILE_READ);
	if (!opened) {
		return Error::WRITE_FAIL;
	}
	file = std::move(opened.value());

	error = verifyWrittenFile(beginningString, endString);

	if (!closeWriter() && error == Error::NONE) {
		error = Error::WRITE_FAIL;
	}

	return error;
}

// Expects `file` to be open for reading; leaves closing it to the caller
Error FileWriter::verifyWrittenFile(char const* beginningString, char const* endString) {
	if (beginningString) {
		int32_t length = strlen(beginningString);
		auto read = file->read(std::span<std::byte>(reinterpret_cast<std::byte*>(miscStringBuffer), length));
		if (!read) {
			return Error::WRITE_FAIL;
		}
		if (memcmp(miscStringBuffer, beginningString, length)) {
			return Error::WRITE_FAIL;
		}
	}

	if (endString) {
		int32_t length = strlen(endString);

		auto sought = file->seek(fileTotalBytesWritten - length);
		if (!sought) {
			return Error::WRITE_FAIL;
		}

		auto read = file->read(std::span<std::byte>(reinterpret_cast<std::byte*>(miscStringBuffer), length));
		if (!read) {
			return Error::WRITE_FAIL;
		}
		if (memcmp(miscStringBuffer, endString, length)) {
			return Error::WRITE_FAIL;
		}
	}

	return Error::NONE;
}
