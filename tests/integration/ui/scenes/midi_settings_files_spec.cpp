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

/// @file
/// @brief `SETTINGS/MIDI/` read and written through deluge::midi::settings, on an empty card (the inline arm: the
///        specs never finish booting). The channel arm is the settings-channel gate's.

#include "libdeluge/file_io.h"
#include "project/device_settings.h"
#include "project/midi_device_ref.h"
#include "project/midi_settings.h"

#include "base/notify/notice_queue.h"
#include "io/file.hpp"
#include "io/midi/midi_settings_files.h"
#include "project/midi_settings_codec.h"
#include "project/midi_settings_store.h"
#include "serialization/write_json.h"
#include "support/printers/midi_settings_printer.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "cppspec.hpp"

#include "support/spec_main.h"

namespace settings = deluge::midi::settings;
using namespace deluge::project;

namespace {

/// The folders a spec writes files into.
void make_folders() {
	for (std::string_view dir : {"SETTINGS", "SETTINGS/MIDI", "SETTINGS/MIDI/Devices", "SETTINGS/MIDI/Mappings"}) {
		(void)deluge::io::mkdir(dir);
	}
}

void write_file(std::string_view path, std::string_view text) {
	make_folders();
	auto file = deluge::io::File::open(path, DELUGE_FILE_WRITE_CREATE);
	if (file.has_value()) {
		(void)file->write(std::as_bytes(std::span{text}));
		(void)file->close();
	}
}

std::optional<std::string> read_file(std::string_view path) {
	auto file = deluge::io::File::open(path, DELUGE_FILE_READ);
	if (!file.has_value()) {
		return std::nullopt;
	}
	std::string text(file->size().value_or(0), '\0');
	(void)file->read(std::as_writable_bytes(std::span{text}));
	(void)file->close();
	return text;
}

/// Removes every file in @p dir.
void empty_folder(std::string_view dir) {
	std::vector<std::string> names;
	if (auto folder = deluge::io::Directory::open(dir); folder.has_value()) {
		for (auto entry = folder->read(); entry.has_value() && entry->has_value(); entry = folder->read()) {
			if (!(*entry)->is_directory) {
				names.emplace_back((*entry)->name);
			}
		}
		(void)folder->close();
	}
	for (const std::string& name : names) {
		(void)deluge::io::unlink(std::string{dir} + "/" + name);
	}
}

/// A card with no MIDI settings files, new or old, and no notices waiting.
void clean_card() {
	empty_folder("SETTINGS/MIDI/Devices");
	empty_folder("SETTINGS/MIDI/Mappings");
	empty_folder("SETTINGS/MIDI");
	for (std::string_view legacy : settings::kLegacyFiles) {
		(void)deluge::io::unlink(legacy);
	}
	deluge::base::notify::Notice drained;
	while (deluge::base::notify::notices().pop(drained)) {}
}

/// The texts of the notices raised since the last call.
std::vector<std::string> raised() {
	std::vector<std::string> texts;
	deluge::base::notify::Notice n;
	while (deluge::base::notify::notices().pop(n)) {
		texts.emplace_back(n.text);
	}
	return texts;
}

bool contains_text(const std::vector<std::string>& texts, std::string_view part) {
	return std::ranges::any_of(texts, [&](const std::string& t) { return t.find(part) != std::string::npos; });
}

MidiDeviceSettings factory(const MidiDeviceRef& device) {
	return MidiDeviceSettings{.device = device};
}

struct Outcome {
	bool ended{false};
	bool ok{false};
};

void record(bool ok, void* ctx) {
	*static_cast<Outcome*>(ctx) = Outcome{.ended = true, .ok = ok};
}

Outcome load(MidiSettings& into) {
	Outcome outcome;
	(void)settings::begin_load(into, &record, &outcome);
	return outcome;
}

Outcome save(MidiSettings& from) {
	Outcome outcome;
	(void)settings::begin_save(from, &factory, &record, &outcome);
	return outcome;
}

MidiControl cc(uint8_t channel, uint8_t number) {
	return MidiControl{.type = MidiControlType::Cc, .channel = channel, .number = number, .extras = {}};
}

const MidiDeviceRef kDin{MidiDin{}};

std::string follow_json(const MidiFollowSettings& follow) {
	return deluge::serialization::write_json(encode_midi_follow(follow, "c1.0.0"));
}

} // namespace

// clang-format off
describe midi_settings_files("SETTINGS/MIDI on the card", ${
	before_each([] { clean_card(); });

	it("a saved store loads back equal", _ {
		MidiSettings written;
		written.follow.kit_root_note = 50;
		written.follow.mappings = {"Commands"};
		written.follow_dirty = true;
		MidiConnection thru;
		thru.thru = true;
		set_device(written, kDin, thru, MidiZones{});
		learn_command(written, GlobalCommand::PLAY, cc(2, 1), std::nullopt, false);
		const Outcome saved = save(written);
		expect(saved.ended).to_equal(true);
		expect(saved.ok).to_equal(true);
		expect(written.follow_dirty).to_equal(false, "a written file is clean");

		MidiSettings read;
		const Outcome loaded = load(read);
		expect(loaded.ok).to_equal(true);
		expect(read.follow).to_equal(written.follow);
		expect(read.follow_state).to_equal(FileState::Loaded);
		expect(read.devices.size()).to_equal(size_t{1});
		expect(read.devices.front().label).to_equal(std::string{"DIN"});
		expect(read.devices.front().settings).to_equal(written.devices.front().settings);
		const auto commands = std::ranges::find(read.library, "Commands", &MappingsFile::name);
		expect(commands->mappings).to_equal(written.library.front().mappings);
		expect(raised()).to_equal(std::vector<std::string>{});
	});

	it("a lone temp file is loaded", _ {
		MidiFollowSettings follow;
		follow.kit_root_note = 52;
		write_file("SETTINGS/MIDI/Follow.json.tmp", follow_json(follow));
		MidiSettings read;
		(void)load(read);
		expect(read.follow.kit_root_note).to_equal(int32_t{52});
		expect(read.follow_state).to_equal(FileState::Loaded);
	});

	it("an unreadable file is not written until changed", _ {
		write_file("SETTINGS/MIDI/Devices/DIN.json", "not json");
		MidiSettings s;
		(void)load(s);
		expect(contains_text(raised(), "DIN.json")).to_equal(true, "a notice names the file");
		s.follow_dirty = true;
		(void)save(s);
		expect(read_file("SETTINGS/MIDI/Devices/DIN.json")).to_equal(std::optional<std::string>{"not json"});
		MidiConnection thru;
		thru.thru = true;
		set_device(s, kDin, thru, MidiZones{});
		(void)save(s);
		MidiSettings read;
		(void)load(read);
		expect(read.devices.size()).to_equal(size_t{1});
		expect(read.devices.front().settings.connection.thru).to_equal(true);
	});

	it("a mappings file cut short mid-write reads as unreadable and changes nothing", _ {
		MidiSettings written;
		written.follow.mappings = {"Commands"};
		written.follow_dirty = true;
		learn_command(written, GlobalCommand::PLAY, cc(2, 1), std::nullopt, false);
		(void)save(written);
		const std::optional<std::string> whole = read_file("SETTINGS/MIDI/Mappings/Commands.json");
		expect(whole.has_value()).to_equal(true);
		const std::string cut = whole.value_or("").substr(0, whole.value_or("").size() / 2);
		write_file("SETTINGS/MIDI/Mappings/Commands.json", cut);
		(void)raised();

		MidiSettings read;
		(void)load(read);
		const auto commands = std::ranges::find(read.library, "Commands", &MappingsFile::name);
		expect(commands != read.library.end() ? commands->mappings.bindings : std::vector<MidiBinding>{1})
		    .to_equal(std::vector<MidiBinding>{});
		const std::vector<std::string> notices = raised();
		expect(std::ranges::count_if(notices, [](const std::string& t) { return t.find("Commands.json") != std::string::npos; }))
		    .to_equal(std::ptrdiff_t{1});
		(void)save(read);
		expect(read_file("SETTINGS/MIDI/Mappings/Commands.json")).to_equal(std::optional<std::string>{cut});
	});

	it("a map a stack names but the card lacks loads empty, with a notice", _ {
		MidiFollowSettings follow;
		follow.mappings = {"Missing"};
		write_file(settings::kFollowPath, follow_json(follow));
		MidiSettings read;
		(void)load(read);
		expect(std::ranges::count(read.library, "Missing", &MappingsFile::name)).to_equal(std::ptrdiff_t{1});
		const auto missing = std::ranges::find(read.library, "Missing", &MappingsFile::name);
		expect(missing->mappings.bindings).to_equal(std::vector<MidiBinding>{});
		expect(missing->state).to_equal(FileState::Absent);
		expect(contains_text(raised(), "Missing")).to_equal(true);
	});

	it("a device file of an unknown kind is refused", _ {
		write_file("SETTINGS/MIDI/Devices/Odd.json",
		           R"({"deluge":{"kind":"midiDevice","schema":11,"firmware":"c9.0.0"},"device":{"port":"thunderbolt"}})");
		MidiSettings read;
		(void)load(read);
		expect(read.devices.size()).to_equal(size_t{0});
		expect(contains_text(raised(), "Odd.json")).to_equal(true);
	});

	it("an old card gets the notice once", _ {
		write_file("SETTINGS/MIDIFollow.XML", "<defaults/>");
		MidiSettings first;
		(void)load(first);
		expect(contains_text(raised(), "deluge-upgrade")).to_equal(true);
		expect(first.follow.legacy_notice_shown).to_equal(true);
		expect(first.follow_dirty).to_equal(true);
		(void)save(first);
		MidiSettings second;
		(void)load(second);
		expect(raised()).to_equal(std::vector<std::string>{});
		expect(second.follow.legacy_notice_shown).to_equal(true);
		expect(read_file("SETTINGS/MIDIFollow.XML")).to_equal(std::optional<std::string>{"<defaults/>"});
	});

	it("a device file deleted takes a lone temp file of it with it", _ {
		MidiConnection thru;
		thru.thru = true;
		MidiSettings held;
		set_device(held, kDin, thru, MidiZones{});
		write_file("SETTINGS/MIDI/Devices/DIN.json.tmp",
		           deluge::serialization::write_json(encode_midi_device(held.devices.front().settings, "c1.0.0")));
		MidiSettings s;
		(void)load(s);
		expect(s.devices.size()).to_equal(size_t{1}, "a power cut left the temp file, and it loads");
		set_device(s, kDin, MidiConnection{}, MidiZones{});
		(void)save(s);
		expect(read_file("SETTINGS/MIDI/Devices/DIN.json.tmp")).to_equal(std::optional<std::string>{});
		MidiSettings read;
		(void)load(read);
		expect(read.devices.size()).to_equal(size_t{0}, "the reset stays reset");
	});

	it("a document larger than any settings file is unreadable", _ {
		write_file(settings::kFollowPath, follow_json(MidiFollowSettings{}) + std::string(300 * 1024, ' '));
		MidiSettings read;
		(void)load(read);
		expect(read.follow_state).to_equal(FileState::Unreadable);
		expect(contains_text(raised(), "Follow.json")).to_equal(true);
	});

	it("a save with nothing to write makes no folders", _ {
		(void)deluge::io::unlink("SETTINGS/MIDI/Devices");
		(void)deluge::io::unlink("SETTINGS/MIDI/Mappings");
		expect(deluge::io::Directory::open("SETTINGS/MIDI/Devices").has_value()).to_equal(false, "the folder went");
		MidiSettings clean;
		const Outcome saved = save(clean);
		expect(saved.ok).to_equal(true);
		expect(deluge::io::Directory::open("SETTINGS/MIDI/Devices").has_value()).to_equal(false);
	});

	it("a device file holding its factory settings and no stack is deleted", _ {
		MidiSettings s;
		MidiConnection thru;
		thru.thru = true;
		set_device(s, kDin, thru, MidiZones{});
		(void)save(s);
		expect(read_file("SETTINGS/MIDI/Devices/DIN.json").has_value()).to_equal(true);
		set_device(s, kDin, MidiConnection{}, MidiZones{});
		(void)save(s);
		expect(read_file("SETTINGS/MIDI/Devices/DIN.json")).to_equal(std::optional<std::string>{});
	});
});
// clang-format on

DELUGE_SPEC(midi_settings_files_spec, midi_settings_files)
