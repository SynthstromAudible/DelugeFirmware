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

#include "project/device_settings.h"
#include "project/midi_device_ref.h"
#include "project/midi_settings.h"
#include "project/midi_settings_store.h"
#include "project/param_address.h"
#include "support/printers/midi_settings_printer.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <cppspec.hpp>

using namespace deluge::project;

namespace {

MidiControl cc(uint8_t channel, uint8_t number) {
	return MidiControl{.type = MidiControlType::Cc, .channel = channel, .number = number, .extras = {}};
}

MidiControl note(uint8_t channel, uint8_t number) {
	return MidiControl{.type = MidiControlType::Note, .channel = channel, .number = number, .extras = {}};
}

MidiBinding command(GlobalCommand c, std::optional<MidiControl> control) {
	return MidiBinding{.control = control, .target = CommandBindingTarget{.command = c}, .extras = {}};
}

MidiBinding param(uint32_t id, std::optional<MidiControl> control) {
	return MidiBinding{.control = control,
	                   .target = ParamBindingTarget{.param = engine_target(id), .scope = ParamScope::Sound},
	                   .extras = {}};
}

MappingsFile map(std::string name, std::vector<MidiBinding> bindings) {
	return MappingsFile{.name = std::move(name),
	                    .mappings = MidiMappings{.bindings = std::move(bindings), .extras = {}},
	                    .state = FileState::Loaded,
	                    .dirty = false};
}

/// A store whose default stack is one map, `Commands`, holding @p bindings.
MidiSettings with_commands(std::vector<MidiBinding> bindings) {
	MidiSettings s;
	s.library.push_back(map("Commands", std::move(bindings)));
	s.follow.mappings = {"Commands"};
	s.follow_state = FileState::Loaded;
	return s;
}

const MappingsFile* find_map(const MidiSettings& s, std::string_view name) {
	const auto found = std::ranges::find(s.library, name, &MappingsFile::name);
	return found != s.library.end() ? &*found : nullptr;
}

const DeviceFile* find_device(const MidiSettings& s, const MidiDeviceRef& ref) {
	const auto found = std::ranges::find_if(s.devices, [&](const DeviceFile& d) { return d.settings.device == ref; });
	return found != s.devices.end() ? &*found : nullptr;
}

std::vector<MidiBinding> bindings_of(const MidiSettings& s, std::string_view name) {
	const MappingsFile* m = find_map(s, name);
	return m != nullptr ? m->mappings.bindings : std::vector<MidiBinding>{};
}

/// Every device's factory settings: the defaults, the MPE port's 7-and-7 zones aside.
MidiDeviceSettings factory(const MidiDeviceRef& ref) {
	MidiDeviceSettings f{.device = ref};
	if (ref == MidiDeviceRef{MidiUsbUpstream{.port = 2}}) {
		f.zones.in = MidiZoneCounts{.lower_members = 7, .upper_members = 7};
		f.zones.out = f.zones.in;
	}
	return f;
}

const MidiDeviceRef kDin{MidiDin{}};
const MidiDeviceRef kSq1Port2{MidiUsbDownstream{.name = "SQ-1", .vendor_id = 0x1c75, .product_id = 0x0288, .port = 2}};

} // namespace

// clang-format off
describe midi_settings_store("the MIDI settings store", ${
	it("learning a command removes it from every map and adds it to the top map of the default stack, creating Learned", _ {
		MidiSettings s = with_commands({command(GlobalCommand::PLAY, note(0, 60)), command(GlobalCommand::RECORD, note(0, 61))});
		s.follow.mappings.clear(); // an empty default stack: the learn makes Learned
		learn_command(s, GlobalCommand::PLAY, cc(2, 1), kDin, false);
		expect(bindings_of(s, "Commands")).to_equal(std::vector{command(GlobalCommand::RECORD, note(0, 61))});
		expect(s.follow.mappings).to_equal(std::vector<std::string>{"Learned"});
		expect(bindings_of(s, "Learned")).to_equal(std::vector{command(GlobalCommand::PLAY, cc(2, 1))});
		expect(find_map(s, "Commands")->dirty).to_equal(true);
		expect(find_map(s, "Learned")->dirty).to_equal(true);
		expect(s.follow_dirty).to_equal(true, "the default stack changed");
	});

	it("learns into the top map of a stack that has one", _ {
		MidiSettings s = with_commands({command(GlobalCommand::PLAY, note(0, 60))});
		learn_command(s, GlobalCommand::RECORD, cc(2, 1), kDin, false);
		expect(bindings_of(s, "Commands")).to_equal(
		    std::vector{command(GlobalCommand::PLAY, note(0, 60)), command(GlobalCommand::RECORD, cc(2, 1))});
		expect(s.follow.mappings).to_equal(std::vector<std::string>{"Commands"});
	});

	it("with differentiation on, a learn goes to the device's stack, creating its file and Learned <label>", _ {
		MidiSettings s = with_commands({command(GlobalCommand::PLAY, note(0, 60))});
		learn_command(s, GlobalCommand::PLAY, cc(2, 1), kDin, true);
		expect(bindings_of(s, "Commands")).to_equal(std::vector<MidiBinding>{}, "the old binding went");
		const DeviceFile* din = find_device(s, kDin);
		expect(din).not_().to_be_null();
		expect(din->label).to_equal(std::string{"DIN"});
		expect(din->settings.mappings).to_equal(std::vector<std::string>{"Learned DIN"});
		expect(din->dirty).to_equal(true);
		expect(bindings_of(s, "Learned DIN")).to_equal(std::vector{command(GlobalCommand::PLAY, cc(2, 1))});
	});

	it("unlearning removes the command from every map", _ {
		MidiSettings s = with_commands({command(GlobalCommand::PLAY, note(0, 60))});
		s.library.push_back(map("Learned DIN", {command(GlobalCommand::PLAY, cc(1, 3))}));
		unlearn_command(s, GlobalCommand::PLAY);
		expect(bindings_of(s, "Commands")).to_equal(std::vector<MidiBinding>{});
		expect(bindings_of(s, "Learned DIN")).to_equal(std::vector<MidiBinding>{});
	});

	it("Reset MIDI Follow keeps the commands", _ {
		MidiSettings s = with_commands({command(GlobalCommand::PLAY, note(0, 60)), param(24, cc(kFollowChannel, 20))});
		s.follow.kit_root_note = 48;
		s.follow.flash_imported = true;
		s.follow.legacy_notice_shown = true;
		reset_follow(s);
		expect(bindings_of(s, "Commands")).to_equal(std::vector{command(GlobalCommand::PLAY, note(0, 60))});
		expect(s.follow.kit_root_note).to_equal(int32_t{36});
		expect(s.follow.flash_imported).to_equal(true);
		expect(s.follow.legacy_notice_shown).to_equal(true);
		expect(s.follow.mappings).to_equal(std::vector<std::string>{"Commands"});
	});

	it("Reset MIDI Devices keeps each device's stack", _ {
		MidiSettings s;
		MidiDeviceSettings mpe = factory(MidiDeviceRef{MidiUsbUpstream{.port = 2}});
		mpe.connection.thru = true;
		mpe.zones.in = MidiZoneCounts{.lower_members = 15, .upper_members = 0};
		mpe.mappings = {"Learned USB MPE"};
		s.devices.push_back(DeviceFile{.label = "USB MPE", .settings = mpe, .state = FileState::Loaded, .dirty = false});
		reset_devices(s, &factory);
		MidiDeviceSettings reset = factory(MidiDeviceRef{MidiUsbUpstream{.port = 2}});
		reset.mappings = {"Learned USB MPE"};
		expect(s.devices.front().settings).to_equal(reset);
		expect(s.devices.front().dirty).to_equal(true);
	});

	it("the flash settings reset unlearns the commands in every map, params kept", _ {
		MidiSettings s = with_commands({command(GlobalCommand::PLAY, note(0, 60)), param(24, cc(kFollowChannel, 20))});
		s.library.push_back(map("Learned DIN", {command(GlobalCommand::UNDO, cc(1, 3))}));
		unlearn_all_commands(s);
		expect(bindings_of(s, "Commands")).to_equal(std::vector{param(24, cc(kFollowChannel, 20))});
		expect(bindings_of(s, "Learned DIN")).to_equal(std::vector<MidiBinding>{});
	});

	it("a device label is its kind's name, a peripheral's product and port, suffixed on collision", _ {
		std::vector<DeviceFile> taken;
		expect(device_label(kDin, taken)).to_equal(std::string{"DIN"});
		expect(device_label(MidiDeviceRef{MidiUsbUpstream{.port = 1}}, taken)).to_equal(std::string{"USB MIDI"});
		expect(device_label(MidiDeviceRef{MidiUsbUpstream{.port = 2}}, taken)).to_equal(std::string{"USB MPE"});
		expect(device_label(MidiDeviceRef{MidiUsbUpstream{.port = 3}}, taken)).to_equal(std::string{"USB SysEx"});
		expect(device_label(kSq1Port2, taken)).to_equal(std::string{"SQ-1 port 2"});
		const MidiDeviceRef any_port{MidiUsbDownstream{.name = "SQ-1", .vendor_id = 0x1c75, .product_id = 0x0288}};
		expect(device_label(any_port, taken)).to_equal(std::string{"SQ-1"});
		taken.push_back(DeviceFile{.label = "SQ-1 port 2", .settings = {.device = kSq1Port2}});
		const MidiDeviceRef other{MidiUsbDownstream{.name = "SQ-1", .vendor_id = 0x1c75, .product_id = 0x0300, .port = 2}};
		expect(device_label(other, taken)).to_equal(std::string{"SQ-1 port 2 (2)"});
		const MidiDeviceRef colon{MidiUsbDownstream{.name = "A:B*C", .vendor_id = 1, .product_id = 2}};
		expect(device_label(colon, taken)).to_equal(std::string{"A_B_C"});
		const MidiDeviceRef dotted{MidiUsbDownstream{.name = "Synth Co.", .vendor_id = 1, .product_id = 3}};
		expect(device_label(dotted, taken)).to_equal(std::string{"Synth Co_"}, "FAT would drop the dot");
		expect(is_file_name(device_label(dotted, taken))).to_equal(true);
	});

	it("a device file holding its factory settings and no stack is default", _ {
		DeviceFile file{.label = "USB MPE", .settings = factory(MidiDeviceRef{MidiUsbUpstream{.port = 2}})};
		expect(is_default(file, &factory)).to_equal(true);
		file.settings.mappings = {"Learned USB MPE"};
		expect(is_default(file, &factory)).to_equal(false, "a stack");
		file.settings.mappings.clear();
		file.settings.connection.thru = true;
		expect(is_default(file, &factory)).to_equal(false, "thru");
	});

	it("setting a device creates its file, and marks it dirty only when it changes", _ {
		MidiSettings s;
		MidiConnection thru;
		thru.thru = true;
		set_device(s, kDin, thru, MidiZones{});
		expect(s.devices.size()).to_equal(size_t{1});
		expect(s.devices.front().label).to_equal(std::string{"DIN"});
		expect(s.devices.front().dirty).to_equal(true);
		s.devices.front().dirty = false;
		set_device(s, kDin, thru, MidiZones{});
		expect(s.devices.front().dirty).to_equal(false, "unchanged");
	});

	it("setting follow's flat settings leaves its stack and flags", _ {
		MidiSettings s = with_commands({});
		s.follow.flash_imported = true;
		MidiFollowSettings flat;
		flat.kit_root_note = 50;
		flat.mappings = {"Other"};
		set_follow(s, flat);
		expect(s.follow.kit_root_note).to_equal(int32_t{50});
		expect(s.follow.mappings).to_equal(std::vector<std::string>{"Commands"});
		expect(s.follow.flash_imported).to_equal(true);
		expect(s.follow_dirty).to_equal(true);
	});
});
// clang-format on

CPPSPEC_SPEC(midi_settings_store)
