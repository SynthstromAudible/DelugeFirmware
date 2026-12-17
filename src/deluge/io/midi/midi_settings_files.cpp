/*
 * Copyright © 2026 Synthstrom Audible Limited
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

#include "io/midi/midi_settings_files.h"

#include "base/error.h"
#include "base/notify/notice_queue.h"
#include "io/file.hpp"
#include "io/stall_bound.h"
#include "libdeluge/channel.h"
#include "libdeluge/file_bytes.h"
#include "libdeluge/file_io.h"
#include "libdeluge/types.h"
#include "project/midi_settings.h"
#include "project/midi_settings_codec.h"
#include "project/midi_settings_store.h"
#include "runtime/app_loop.h"
#include "serialization/parse_json.h"
#include "serialization/release_version.h"
#include "serialization/value.h"
#include "serialization/write_json.h"
#include "storage/byte_channel.h"
#include "storage/directory_open.h"
#include "storage/temp_swap.h"

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <iterator>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace deluge::midi::settings {

namespace {

namespace bytes = deluge::storage::bytes;
using project::DeviceFile;
using project::FileState;
using project::MappingsFile;
using project::MidiSettings;

/// The extension every settings file has.
constexpr std::string_view kJson = ".json";
/// The extension a file being swapped in has while it is beside its target.
constexpr std::string_view kTmp = ".tmp";
/// What a read asks for first; a larger file is read again into the size the channel reports.
constexpr uint32_t kFirstReadBytes = 4096;
/// The largest settings document read: past it a file is not one the firmware or the converter wrote (the factory map
/// unbound whole is under 20 KB), and reading it would take that much memory at boot.
constexpr uint32_t kMaxDocumentBytes = 256 * 1024;

/// @name One card operation
/// @{

/// How an operation ended.
enum class Result : uint8_t {
	Pending, ///< not yet
	Ok,      ///< it did what was asked
	Absent,  ///< the file or folder is not there
	Failed,  ///< the card refused it or never answered
};

struct Op {
	enum class Kind : uint8_t {
		Read,     ///< `path`'s bytes into `bytes`
		Write,    ///< `bytes` over `path`
		Unlink,   ///< `path` removed
		MkdirAll, ///< every folder of `path` made
		Swap,     ///< `temp` renamed over `path`
		List,     ///< the files in folder `path` into `names`
		Nothing,  ///< nothing: the place a continuation runs in the order
	};
	Kind kind{Kind::Nothing};
	std::string path;
	std::string temp;
	std::string bytes; ///< a read's or write's document; the channel borrows it while `issued`
	std::vector<std::string> names;
	Result result{Result::Pending};
	bool started{false};
	bool issued{false}; ///< a read or write the channel accepted and has not answered
	storage::TempSwap swap;
	storage::DirectoryOpen open;
	io::StallBound bound;
};

/// What runs when an operation ends; it may take what the operation read. It may queue more, which run before anything
/// queued earlier.
using Then = std::function<void(Op&)>;

struct Step {
	Op op;
	Then then;
};

/// The load or save running.
struct Job {
	MidiSettings* store{nullptr};
	project::FactoryDevice factory{nullptr};
	Done done{nullptr};
	void* ctx{nullptr};
	bool ok{true}; ///< no operation the card refused
	bool running{false};
	bool took{false};  ///< a save merged a map the card held into the store's
	uint32_t mount{0}; ///< the card's mount generation when it began: another card is not this job's
};

bool g_took_from_card = false;
std::deque<Step> g_steps;   ///< the front is the operation in hand
std::vector<Step> g_queued; ///< queued by the continuation running, to go in front of the rest
Job g_job;

void queue(Op::Kind kind, std::string path, Then then, std::string payload = {}, std::string temp = {}) {
	Step& step = g_queued.emplace_back();
	step.op.kind = kind;
	step.op.path = std::move(path);
	step.op.temp = std::move(temp);
	step.op.bytes = std::move(payload);
	step.then = std::move(then);
}

/// Puts what was queued in front of what was queued before it, so each continuation's work runs depth first.
void admit_queued() {
	g_steps.insert(g_steps.begin(), std::make_move_iterator(g_queued.begin()), std::make_move_iterator(g_queued.end()));
	g_queued.clear();
}

void wake() {
	runtime::appLoop.request(bytes::serviceJob);
}

void channel_done(void* ctx, bytes::SettingsOutcome outcome) {
	Op& op = *static_cast<Op*>(ctx);
	switch (outcome) {
	case bytes::SettingsOutcome::Parsed:
	case bytes::SettingsOutcome::Written:
		op.result = Result::Ok;
		break;
	case bytes::SettingsOutcome::Absent:
		op.result = Result::Absent;
		break;
	case bytes::SettingsOutcome::Unreadable:
	case bytes::SettingsOutcome::WriteFailed:
		op.result = Result::Failed;
		break;
	}
	wake();
}

/// Hands @p op to the byte channel. Whether the channel took it; a document read or write, a listing and a swap are
/// polled instead.
bool submit(Op& op) {
	switch (op.kind) {
	case Op::Kind::Read:
	case Op::Kind::Write:
		op.bound.reset();
		return true; // whole documents, of any size: issued and collected by poll_document
	case Op::Kind::Unlink:
		return bytes::submitUnlink(op.path.c_str(), &channel_done, &op);
	case Op::Kind::MkdirAll:
		return bytes::submitMkdirAll(op.path.c_str(), &channel_done, &op);
	case Op::Kind::Swap:
		op.swap.begin(op.path, op.temp);
		op.bound.reset();
		return true;
	case Op::Kind::List:
	case Op::Kind::Nothing:
		return true;
	}
	return false;
}

Result read_inline(Op& op) {
	auto file = io::File::open(op.path, DELUGE_FILE_READ);
	if (!file.has_value()) {
		return file.error() == io::Status::NOT_FOUND ? Result::Absent : Result::Failed;
	}
	const auto size = file->size();
	if (size.value_or(0) > kMaxDocumentBytes) {
		(void)file->close();
		return Result::Failed;
	}
	op.bytes.assign(size.value_or(0), '\0');
	const auto read = file->read(std::as_writable_bytes(std::span{op.bytes}));
	(void)file->close();
	return size.has_value() && read.has_value() && read->size() == op.bytes.size() ? Result::Ok : Result::Failed;
}

Result write_inline(const Op& op) {
	auto file = io::File::open(op.path, DELUGE_FILE_WRITE_CREATE);
	if (!file.has_value()) {
		return Result::Failed;
	}
	const auto written = file->write(std::as_bytes(std::span{op.bytes}));
	const auto closed = file->close();
	return written.has_value() && *written == op.bytes.size() && closed.has_value() ? Result::Ok : Result::Failed;
}

Result mkdir_all_inline(const Op& op) {
	for (size_t slash = op.path.find('/');; slash = op.path.find('/', slash + 1)) {
		const std::string_view folder = std::string_view{op.path}.substr(0, slash);
		const auto made = io::mkdir(folder);
		if (!made.has_value() && made.error() != io::Status::EXISTS) {
			return Result::Failed;
		}
		if (slash == std::string::npos) {
			return Result::Ok;
		}
	}
}

/// Does @p op where blocking is legal: before boot, and in the specs.
Result run_inline(Op& op) {
	switch (op.kind) {
	case Op::Kind::Read:
		return read_inline(op);
	case Op::Kind::Write:
		return write_inline(op);
	case Op::Kind::Unlink: {
		const auto removed = io::unlink(op.path);
		return removed.has_value()                        ? Result::Ok
		       : removed.error() == io::Status::NOT_FOUND ? Result::Absent
		                                                  : Result::Failed;
	}
	case Op::Kind::MkdirAll:
		return mkdir_all_inline(op);
	case Op::Kind::Swap:
		return storage::swapSynchronously(op.path, op.temp) ? Result::Ok : Result::Failed;
	case Op::Kind::List:
		return Result::Pending; // polled, as through the channel
	case Op::Kind::Nothing:
		return Result::Ok;
	}
	return Result::Failed;
}

/// One poll of the swap in hand. Whether it ended.
bool poll_swap(Op& op) {
	switch (op.swap.step()) {
	case storage::SwapTick::Done:
		op.result = Result::Ok;
		return true;
	case storage::SwapTick::Failed:
		op.result = Result::Failed;
		return true;
	case storage::SwapTick::Advanced:
		op.bound.reset();
		wake();
		return false;
	case storage::SwapTick::Waiting:
		if (op.bound.tick()) {
			op.result = Result::Failed;
			return true;
		}
		runtime::appLoop.requestAt(bytes::serviceJob, op.bound.deadlineUs());
		return false;
	}
	return false;
}

/// Whether the card was remounted since the running job began: a card swapped, which nothing more is done to.
[[nodiscard]] bool card_changed() {
	return g_job.running && deluge_efatfs_mount_generation() != g_job.mount;
}

/// Asks again for a document read or write the channel refused, within the stall bound: only a channel that finished
/// nothing in that span fails it. Whether it ended.
bool refused(Op& op) {
	if (op.bound.tick(deluge_file_bytes_progress())) {
		op.result = Result::Failed;
		return true;
	}
	runtime::appLoop.requestAt(bytes::serviceJob,
	                           std::min(op.bound.deadlineUs(), runtime::nowUs() + bytes::kRefusedRecheckUs));
	return false;
}

/// Waits on a document read or write the channel accepted. Never given up: the channel borrows the op's bytes and
/// cannot be cancelled. Its answer wakes the job; the re-check guards against a lost wake.
bool waiting() {
	runtime::appLoop.requestAt(bytes::serviceJob, runtime::nowUs() + bytes::kWriteFromRecheckUs);
	return false;
}

/// One poll of a whole-document read into the op's bytes, of any size: the channel reads into them rather than
/// copying through its own bounded buffer, so a large mappings file reads as a small one does. Whether it ended.
bool poll_read(Op& op) {
	if (!op.issued) {
		if (card_changed()) {
			op.result = Result::Failed;
			return true;
		}
		if (op.bytes.empty()) {
			op.bytes.resize(kFirstReadBytes);
		}
		if (!deluge_file_bytes_request_read_into(op.path.c_str(), op.bytes.data(),
		                                         static_cast<uint32_t>(op.bytes.size()))) {
			return refused(op);
		}
		op.issued = true;
		op.bound.reset();
		return waiting();
	}
	uint32_t got = 0;
	DelugeStatus error = DELUGE_OK;
	uint32_t needed = 0;
	switch (deluge_file_bytes_collect_read_into(op.path.c_str(), &got, &error, &needed)) {
	case DELUGE_CHANNEL_PENDING:
		return waiting();
	case DELUGE_CHANNEL_READY:
		op.issued = false;
		op.bytes.resize(got);
		op.result = Result::Ok;
		return true;
	case DELUGE_CHANNEL_FAILED:
		op.issued = false;
		if (error == DELUGE_ERR_NO_MEMORY && needed > op.bytes.size() && needed <= kMaxDocumentBytes) {
			op.bytes.resize(needed); // larger than asked for: read again into its own size
			wake();
			return false;
		}
		op.bytes.clear();
		op.result = error == DELUGE_ERR_NOT_FOUND ? Result::Absent : Result::Failed;
		return true;
	default: // never keyed: nothing is coming, so ask again
		op.issued = false;
		wake();
		return false;
	}
}

/// One poll of a whole-document write from the op's bytes, of any size. Whether it ended.
bool poll_write(Op& op) {
	if (!op.issued) {
		if (card_changed()) {
			op.result = Result::Failed; // never onto the card now in the slot
			return true;
		}
		if (!deluge_file_bytes_request_write_from(op.path.c_str(), op.bytes.data(),
		                                          static_cast<uint32_t>(op.bytes.size()), true)) {
			return refused(op);
		}
		op.issued = true;
		op.bound.reset();
		return waiting();
	}
	uint32_t written = 0;
	DelugeStatus error = DELUGE_OK;
	switch (deluge_file_bytes_collect_write_from(op.path.c_str(), &written, &error)) {
	case DELUGE_CHANNEL_PENDING:
		return waiting();
	case DELUGE_CHANNEL_READY:
		op.issued = false;
		op.result = written == op.bytes.size() ? Result::Ok : Result::Failed;
		return true;
	case DELUGE_CHANNEL_FAILED:
		op.issued = false;
		op.result = Result::Failed;
		return true;
	default: // never keyed: nothing is coming, so ask again
		op.issued = false;
		wake();
		return false;
	}
}

[[nodiscard]] bool ends_with_caseless(std::string_view text, std::string_view end) {
	return text.size() >= end.size()
	       && std::ranges::equal(text.substr(text.size() - end.size()), end, [](char a, char b) {
		          return std::tolower(static_cast<unsigned char>(a)) == std::tolower(static_cast<unsigned char>(b));
	          });
}

/// One poll of the listing in hand. Whether it ended.
bool poll_list(Op& op) {
	auto folder = op.open.poll(op.path.c_str(), false);
	if (!folder.has_value()) {
		switch (folder.error()) {
		case Error::LISTING_DEFERRED:
			runtime::appLoop.requestAt(bytes::serviceJob, op.open.deadlineUs());
			return false;
		case Error::FOLDER_DOESNT_EXIST:
			op.result = Result::Absent;
			return true;
		default:
			op.result = Result::Failed;
			return true;
		}
	}
	for (auto entry = folder->read(); entry.has_value() && entry->has_value(); entry = folder->read()) {
		const DelugeDirEntry& e = **entry;
		if (!e.is_directory && e.name[0] != '.') {
			op.names.emplace_back(e.name);
		}
	}
	(void)folder->close();
	op.result = Result::Ok;
	return true;
}

/// Advances @p op. Whether it ended.
bool advance(Op& op) {
	if (!op.started) {
		op.started = true;
		if (bytes::usingByteChannel()) {
			if (!submit(op)) {
				op.result = Result::Failed;
			}
			else if (op.kind == Op::Kind::Nothing) {
				op.result = Result::Ok;
			}
		}
		else if (op.kind != Op::Kind::List) {
			op.result = run_inline(op);
		}
	}
	if (op.result != Result::Pending) {
		return true;
	}
	switch (op.kind) {
	case Op::Kind::Read:
		return poll_read(op);
	case Op::Kind::Write:
		return poll_write(op);
	case Op::Kind::Swap:
		return poll_swap(op);
	case Op::Kind::List:
		return poll_list(op);
	default:
		return false; // the channel's answer wakes the job
	}
}

/// @}

/// @name Files
/// @{

[[nodiscard]] std::string file_name(std::string_view path) {
	const size_t slash = path.rfind('/');
	return std::string{slash == std::string_view::npos ? path : path.substr(slash + 1)};
}

void notice(std::string text) {
	base::notify::notice_text(text);
}

void notice_unreadable(std::string_view path) {
	notice("Unreadable: " + file_name(path));
}

/// What a settings file read found.
struct Document {
	Result result{Result::Absent};
	std::string bytes;
	std::string path; ///< the file it was read from: the target, or its temp file
};

/// Reads @p path, or when it is absent the temp file a swap left in its place.
void read_document(std::string path, std::function<void(const Document&)> then) {
	queue(Op::Kind::Read, path, [path, then](Op& read) {
		if (read.result != Result::Absent) {
			then(Document{.result = read.result, .bytes = std::move(read.bytes), .path = path});
			return;
		}
		std::string temp = storage::tempPathFor(path);
		queue(Op::Kind::Read, temp, [temp, then](Op& fallback) {
			then(Document{.result = fallback.result, .bytes = std::move(fallback.bytes), .path = temp});
		});
	});
}

/// The value @p document holds, decoded by @p decode; none, with a notice naming the file, when it holds none.
template <typename Decode>
[[nodiscard]] auto decoded(const Document& document, Decode decode)
    -> std::optional<decltype(decode(std::declval<const serialization::Value&>())->value)> {
	if (document.result == Result::Failed) {
		g_job.ok = false;
	}
	if (document.result != Result::Ok) {
		if (document.result == Result::Failed) {
			notice_unreadable(document.path);
		}
		return std::nullopt;
	}
	const std::optional<serialization::Value> root = serialization::parse_json(document.bytes);
	if (root.has_value()) {
		auto loaded = decode(*root);
		if (loaded.has_value()) {
			return std::move(loaded->value);
		}
	}
	notice_unreadable(document.path);
	return std::nullopt;
}

/// Writes @p text over @p target: whole beside it, then swapped in. @p then hears whether it is there.
void write_file(std::string target, std::string text, std::function<void(bool)> then) {
	std::string temp = storage::tempPathFor(target);
	queue(
	    Op::Kind::Write, temp,
	    [target, temp, then](Op& written) {
		    if (written.result != Result::Ok) {
			    storage::discardTemp(temp);
			    then(false);
			    return;
		    }
		    queue(Op::Kind::Swap, target, [then](Op& swapped) { then(swapped.result == Result::Ok); }, {}, temp);
	    },
	    std::move(text));
}

[[nodiscard]] std::string device_path(std::string_view label) {
	return std::string{kDevicesDir} + "/" + std::string{label} + std::string{kJson};
}

[[nodiscard]] std::string map_path(std::string_view name) {
	return std::string{kMappingsDir} + "/" + std::string{name} + std::string{kJson};
}

/// @}

/// @name Loading
/// @{

void load_maps() {
	MidiSettings& store = *g_job.store;
	std::vector<std::string> names;
	const auto add = [&](const std::vector<std::string>& stack) {
		for (const std::string& name : stack) {
			if (std::ranges::find(names, name) == names.end()) {
				names.push_back(name);
			}
		}
	};
	add(store.follow.mappings);
	for (const DeviceFile& device : store.devices) {
		add(device.settings.mappings);
	}
	for (const std::string& name : names) {
		read_document(map_path(name), [name](const Document& document) {
			MappingsFile file{.name = name, .mappings = {}};
			if (auto mappings = decoded(document, &project::decode_midi_mappings); mappings.has_value()) {
				file.mappings = std::move(*mappings);
				file.state = FileState::Loaded;
			}
			else if (document.result == Result::Absent) {
				notice("MIDI map missing: " + name);
			}
			else {
				file.state = FileState::Unreadable;
			}
			g_job.store->library.push_back(std::move(file));
		});
	}
}

/// The labels of the device files @p names holds: `<label>.json`, or a lone `<label>.json.tmp`.
[[nodiscard]] std::set<std::string> device_labels(const std::vector<std::string>& names) {
	std::set<std::string> labels;
	for (const std::string& name : names) {
		std::string_view base{name};
		if (ends_with_caseless(base, kTmp)) {
			base.remove_suffix(kTmp.size());
		}
		if (ends_with_caseless(base, kJson)) {
			base.remove_suffix(kJson.size());
			labels.emplace(base);
		}
	}
	return labels;
}

void load_devices() {
	queue(Op::Kind::List, std::string{kDevicesDir}, [](Op& listed) {
		if (listed.result == Result::Failed) {
			g_job.ok = false;
		}
		for (const std::string& label : device_labels(listed.names)) {
			read_document(device_path(label), [label](const Document& document) {
				if (auto device = decoded(document, &project::decode_midi_device); device.has_value()) {
					g_job.store->devices.push_back(
					    DeviceFile{.label = label, .settings = std::move(*device), .state = FileState::Loaded});
				}
			});
		}
		queue(Op::Kind::Nothing, {}, [](const Op&) { load_maps(); });
	});
}

/// With no `Follow.json`: the notice, once, when the card holds an old MIDI file.
void check_legacy(size_t index) {
	if (index >= kLegacyFiles.size()) {
		return;
	}
	queue(Op::Kind::Read, std::string{kLegacyFiles[index]}, [index](Op& read) {
		if (read.result != Result::Ok) {
			check_legacy(index + 1);
			return;
		}
		MidiSettings& store = *g_job.store;
		notice("MIDI settings: run deluge-upgrade");
		store.follow.legacy_notice_shown = true;
		store.follow_dirty = true;
	});
}

void load_follow() {
	read_document(std::string{kFollowPath}, [](const Document& document) {
		MidiSettings& store = *g_job.store;
		if (auto follow = decoded(document, &project::decode_midi_follow); follow.has_value()) {
			store.follow = std::move(*follow);
			store.follow_state = FileState::Loaded;
		}
		else if (document.result == Result::Absent) {
			check_legacy(0);
		}
		else {
			store.follow_state = FileState::Unreadable;
		}
		queue(Op::Kind::Nothing, {}, [](const Op&) { load_devices(); });
	});
}

/// @}

/// @name Saving
/// @{

void save_follow(MidiSettings& store) {
	if (!store.follow_dirty) {
		return;
	}
	store.follow_dirty = false;
	std::string text =
	    serialization::write_json(project::encode_midi_follow(store.follow, serialization::kReleaseShortString));
	write_file(std::string{kFollowPath}, std::move(text), [](bool ok) {
		MidiSettings& s = *g_job.store;
		if (ok) {
			s.follow_state = FileState::Loaded;
			return;
		}
		g_job.ok = false;
		s.follow_dirty = true;
	});
}

/// The device file labelled @p label in the store, if it is still there.
[[nodiscard]] DeviceFile* device_labelled(std::string_view label) {
	auto& devices = g_job.store->devices;
	const auto found = std::ranges::find(devices, label, &DeviceFile::label);
	return found != devices.end() ? &*found : nullptr;
}

void save_device(DeviceFile& file) {
	file.dirty = false;
	std::string label = file.label;
	const auto ended = [label](FileState state) {
		return [label, state](bool ok) {
			DeviceFile* now = device_labelled(label);
			if (now == nullptr) {
				return;
			}
			if (ok) {
				now->state = state;
				return;
			}
			g_job.ok = false;
			now->dirty = true;
		};
	};
	if (project::is_default(file, g_job.factory)) {
		// The temp file too: a power cut mid-swap may have left only it, which a boot loads in the file's place.
		queue(Op::Kind::Unlink, device_path(label), [label, done = ended(FileState::Absent)](Op& removed) {
			if (removed.result == Result::Failed) {
				done(false);
				return;
			}
			queue(Op::Kind::Unlink, storage::tempPathFor(device_path(label)),
			      [done](Op& temp) { done(temp.result != Result::Failed); });
		});
		return;
	}
	write_file(
	    device_path(label),
	    serialization::write_json(project::encode_midi_device(file.settings, serialization::kReleaseShortString)),
	    ended(FileState::Loaded));
}

/// @p ours over @p theirs: the card's bindings, less any whose target one of ours binds, then ours.
[[nodiscard]] std::vector<project::MidiBinding> merged(std::vector<project::MidiBinding> theirs,
                                                       const std::vector<project::MidiBinding>& ours) {
	std::erase_if(theirs, [&](const project::MidiBinding& t) {
		return std::ranges::any_of(ours, [&](const project::MidiBinding& o) { return o.target == t.target; });
	});
	theirs.insert(theirs.end(), ours.begin(), ours.end());
	return theirs;
}

void write_map(MappingsFile& file);

void save_map(MappingsFile& file) {
	file.dirty = false;
	if (file.state != FileState::Absent) {
		write_map(file); // read from the card, or unreadable there and changed since: what the store holds is the file
		return;
	}
	// Never read: made by a learn, or named by a stack that was not. The card may hold one all the same (an unreadable
	// Follow.json named it); what it holds is kept under the store's bindings rather than written over.
	std::string name = file.name;
	queue(Op::Kind::Read, map_path(name), [name](Op& read) {
		auto& library = g_job.store->library;
		const auto found = std::ranges::find(library, name, &MappingsFile::name);
		if (found == library.end()) {
			return;
		}
		if (read.result == Result::Ok) {
			const std::optional<serialization::Value> root = serialization::parse_json(read.bytes);
			if (root.has_value()) {
				if (auto theirs = project::decode_midi_mappings(*root); theirs.has_value()) {
					found->mappings.bindings = merged(std::move(theirs->value.bindings), found->mappings.bindings);
					g_job.took = true;
				}
			}
		}
		write_map(*found);
	});
}

void write_map(MappingsFile& file) {
	std::string name = file.name;
	write_file(
	    map_path(name),
	    serialization::write_json(project::encode_midi_mappings(file.mappings, serialization::kReleaseShortString)),
	    [name](bool ok) {
		    auto& library = g_job.store->library;
		    const auto found = std::ranges::find(library, name, &MappingsFile::name);
		    if (found == library.end()) {
			    return;
		    }
		    if (ok) {
			    found->state = FileState::Loaded;
			    return;
		    }
		    g_job.ok = false;
		    found->dirty = true;
	    });
}

/// @}

void finish() {
	if (!g_job.running) {
		return;
	}
	const Job ended = g_job;
	g_job = Job{};
	g_took_from_card = ended.took;
	if (ended.done != nullptr) {
		ended.done(ended.ok, ended.ctx);
	}
}

/// Starts @p job with what was queued for it.
void start(Job job) {
	g_job = job;
	g_job.running = true;
	g_job.mount = deluge_efatfs_mount_generation();
	admit_queued();
	service();
}

} // namespace

bool busy() {
	return g_job.running;
}

bool took_from_card() {
	return g_took_from_card;
}

void service() {
	while (!g_steps.empty()) {
		if (!advance(g_steps.front().op)) {
			return;
		}
		if (card_changed()) {
			// The card was swapped: what is left was meant for the one taken out. Only the operation in hand had
			// started, and it has ended, so nothing the channel holds goes with the rest.
			g_steps.clear();
			g_queued.clear();
			g_job.ok = false;
			break;
		}
		Step step = std::move(g_steps.front());
		g_steps.pop_front();
		if (step.then) {
			step.then(step.op);
		}
		admit_queued();
	}
	finish();
}

bool begin_load(MidiSettings& into, Done done, void* ctx) {
	if (busy()) {
		return false;
	}
	into = MidiSettings{};
	g_job.store = &into; // the continuations queued below read it
	load_follow();
	start(Job{.store = &into, .factory = nullptr, .done = done, .ctx = ctx});
	return true;
}

bool begin_save(MidiSettings& from, project::FactoryDevice factory, Done done, void* ctx) {
	if (busy()) {
		return false;
	}
	g_job.store = &from;
	g_job.factory = factory;
	const bool anything = from.follow_dirty || std::ranges::any_of(from.devices, &DeviceFile::dirty)
	                      || std::ranges::any_of(from.library, &MappingsFile::dirty);
	if (!anything) {
		start(Job{.store = &from, .factory = factory, .done = done, .ctx = ctx}); // nothing to write: ends at once
		return true;
	}
	for (std::string_view folder : {kDevicesDir, kMappingsDir}) {
		queue(Op::Kind::MkdirAll, std::string{folder}, [](Op& made) {
			if (made.result == Result::Failed) {
				g_job.ok = false;
			}
		});
	}
	save_follow(from);
	for (DeviceFile& file : from.devices) {
		if (file.dirty) {
			save_device(file);
		}
	}
	for (MappingsFile& file : from.library) {
		if (file.dirty) {
			save_map(file);
		}
	}
	start(Job{.store = &from, .factory = factory, .done = done, .ctx = ctx});
	return true;
}

bool begin_clear(Done done, void* ctx) {
	if (busy()) {
		return false;
	}
	const auto note_failure = [](Op& removed) {
		if (removed.result == Result::Failed) {
			g_job.ok = false;
		}
	};
	for (std::string_view folder : {kDevicesDir, kMappingsDir}) {
		queue(Op::Kind::List, std::string{folder}, [folder, note_failure](Op& listed) {
			for (const std::string& name : listed.names) {
				queue(Op::Kind::Unlink, std::string{folder} + "/" + name, note_failure);
			}
		});
	}
	queue(Op::Kind::Unlink, std::string{kFollowPath}, note_failure);
	queue(Op::Kind::Unlink, storage::tempPathFor(kFollowPath), note_failure);
	start(Job{.store = nullptr, .factory = nullptr, .done = done, .ctx = ctx});
	return true;
}

} // namespace deluge::midi::settings
