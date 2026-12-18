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
#include "project/midi_resolver.h"
#include "project/midi_settings.h"
#include "project/midi_settings_projection.h"
#include "project/midi_settings_store.h"
#include "project/param_address.h"
#include "support/printers/mapping_printer.h"
#include "support/printers/midi_settings_printer.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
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

MidiBinding sound(uint32_t id, std::optional<MidiControl> control) {
	return MidiBinding{.control = control,
	                   .target = ParamBindingTarget{.param = engine_target(id), .scope = ParamScope::Sound},
	                   .extras = {}};
}

MidiBinding global(uint32_t id, std::optional<MidiControl> control) {
	return MidiBinding{.control = control,
	                   .target = ParamBindingTarget{.param = engine_target(id), .scope = ParamScope::Global},
	                   .extras = {}};
}

MappingsFile map(std::string name, std::vector<MidiBinding> bindings) {
	return MappingsFile{.name = std::move(name),
	                    .mappings = MidiMappings{.bindings = std::move(bindings), .extras = {}},
	                    .state = FileState::Loaded,
	                    .dirty = false};
}

DeviceFile device(std::string label, MidiDeviceRef ref, std::vector<std::string> stack) {
	DeviceFile file{.label = std::move(label), .settings = {.device = std::move(ref)}, .state = FileState::Loaded};
	file.settings.mappings = std::move(stack);
	return file;
}

/// Follow on its CC: lpfFrequency (24) on 74 and resonance (25) on 71 for the sound, reverb (40) on 91 globally.
const MidiMappings kFactory{.bindings = {sound(24, cc(kFollowChannel, 74)), sound(25, cc(kFollowChannel, 71)),
                                         global(40, cc(kFollowChannel, 91))},
                            .extras = {}};

const MidiDeviceRef kDin{MidiDin{}};
const MidiDeviceRef kSq1AnyPort{MidiUsbDownstream{.name = "SQ-1", .vendor_id = 0x1c75, .product_id = 0x0288}};

std::optional<ParamTarget> param_on(const std::array<std::optional<ParamTarget>, 128>& table, uint8_t cc) {
	return table[cc];
}

const CommandSlot& slot(const std::array<CommandSlot, kGlobalCommandCount>& slots, GlobalCommand c) {
	return slots[std::to_underlying(c)];
}

/// A store whose default stack is @p stack over @p library.
MidiSettings store(std::vector<MappingsFile> library, std::vector<std::string> stack) {
	MidiSettings s;
	s.library = std::move(library);
	s.follow.mappings = std::move(stack);
	s.follow_state = FileState::Loaded;
	return s;
}

LegacySlot unlearned() {
	return LegacySlot{.channel_or_zone = 255, .note_or_cc = 255, .device = std::nullopt};
}

} // namespace

// clang-format off
describe midi_settings_projection("the MIDI settings store's projections", ${
	it("command slots take the default stack before device stacks", _ {
		MidiSettings s = store({map("Commands", {command(GlobalCommand::PLAY, note(0, 60))}),
		                        map("Learned DIN", {command(GlobalCommand::PLAY, cc(1, 3)), command(GlobalCommand::RECORD, cc(1, 4))})},
		                       {"Commands"});
		s.devices.push_back(device("DIN", kDin, {"Learned DIN"}));
		const auto slots = command_slots(s, kFactory);
		expect(slot(slots, GlobalCommand::PLAY).control).to_equal(std::optional{note(0, 60)});
		expect(slot(slots, GlobalCommand::PLAY).device.has_value()).to_equal(false, "the default stack names no device");
		expect(slot(slots, GlobalCommand::RECORD).control).to_equal(std::optional{cc(1, 4)});
		expect(slot(slots, GlobalCommand::UNDO).control).to_equal(std::optional<MidiControl>{});
	});

	it("a device stack's command is its slot's device", _ {
		MidiSettings s = store({map("Learned SQ-1", {command(GlobalCommand::UNDO, cc(4, 61))})}, {});
		s.devices.push_back(device("DIN", kDin, {}));
		s.devices.push_back(device("SQ-1", kSq1AnyPort, {"Learned SQ-1"}));
		const auto slots = command_slots(s, kFactory);
		expect(slot(slots, GlobalCommand::UNDO).device).to_equal(std::optional{kSq1AnyPort});
		expect(slot(slots, GlobalCommand::UNDO).control).to_equal(std::optional{cc(4, 61)});
	});

	it("follow CCs fall back to the factory map and a none hides it", _ {
		MidiSettings s = store({map("Converted", {sound(25, std::nullopt)})}, {"Converted"});
		const FollowCcs ccs = follow_ccs(s, kFactory);
		expect(param_on(ccs.sound, 74)).to_equal(std::optional{engine_target(24)});
		expect(param_on(ccs.sound, 71)).to_equal(std::optional<ParamTarget>{}, "unbound in Converted");
		expect(param_on(ccs.global, 91)).to_equal(std::optional{engine_target(40)});
	});

	it("two params on one CC: the last-written keeps it", _ {
		MidiSettings s = store({map("Converted", {sound(30, cc(kFollowChannel, 74))})}, {"Converted"});
		const FollowCcs ccs = follow_ccs(s, kFactory);
		expect(param_on(ccs.sound, 74)).to_equal(std::optional{engine_target(30)}, "the default stack is written after the factory");
	});

	it("one param on two CCs follows both", _ {
		MidiSettings s = store({map("Converted", {sound(31, cc(kFollowChannel, 10)), sound(31, cc(kFollowChannel, 11))})},
		                       {"Converted"});
		const FollowCcs ccs = follow_ccs(s, kFactory);
		expect(param_on(ccs.sound, 10)).to_equal(std::optional{engine_target(31)});
		expect(param_on(ccs.sound, 11)).to_equal(std::optional{engine_target(31)});
	});

	it("lists the bindings the tables took in the order written, the factory's before the stack's", _ {
		MidiSettings s = store({map("Converted", {sound(31, cc(kFollowChannel, 10)), sound(31, cc(kFollowChannel, 11))})},
		                       {"Converted"});
		const FollowCcs ccs = follow_ccs(s, kFactory);
		std::vector<FollowCc> last_two;
		if (ccs.written.size() >= 2) {
			last_two.assign(ccs.written.end() - 2, ccs.written.end());
		}
		expect(last_two).to_equal(std::vector<FollowCc>{{.cc = 10, .param = engine_target(31), .scope = ParamScope::Sound},
		                                                {.cc = 11, .param = engine_target(31), .scope = ParamScope::Sound}});
		const auto first_global = std::ranges::find(ccs.written, ParamScope::Global, &FollowCc::scope);
		const std::optional<uint8_t> first_global_cc =
		    first_global == ccs.written.end() ? std::nullopt : std::optional<uint8_t>{first_global->cc};
		expect(first_global_cc).to_equal(std::optional<uint8_t>{91}, "the factory's reverb CC first among the song's");
	});

	it("the import puts device-less slots in Commands and a device's slot in its stack", _ {
		MidiSettings s = store({map("Converted", {})}, {"Converted"});
		std::array<LegacySlot, kGlobalCommandCount> slots{};
		std::ranges::fill(slots, unlearned());
		slots[std::to_underlying(GlobalCommand::PLAY)] = LegacySlot{.channel_or_zone = 0, .note_or_cc = 60, .device = std::nullopt};
		slots[std::to_underlying(GlobalCommand::RECORD)] = LegacySlot{.channel_or_zone = 19, .note_or_cc = 4, .device = kDin};
		import_flash(s, slots, std::nullopt);
		expect(s.follow.mappings).to_equal(std::vector<std::string>{"Commands", "Converted"}, "Commands goes under what is there");
		const auto commands = std::ranges::find(s.library, "Commands", &MappingsFile::name);
		expect(commands->mappings.bindings).to_equal(std::vector{command(GlobalCommand::PLAY, note(0, 60))});
		expect(s.devices.size()).to_equal(size_t{1});
		expect(s.devices.front().settings.mappings).to_equal(std::vector<std::string>{"Learned DIN"});
		const auto learned = std::ranges::find(s.library, "Learned DIN", &MappingsFile::name);
		expect(learned->mappings.bindings).to_equal(std::vector{command(GlobalCommand::RECORD, cc(1, 4))});
		expect(s.follow.flash_imported).to_equal(true);
		expect(s.follow_dirty).to_equal(true);
	});

	it("the import skips a slot with no note for a command that needs one", _ {
		MidiSettings s;
		std::array<LegacySlot, kGlobalCommandCount> slots{};
		std::ranges::fill(slots, unlearned());
		slots[std::to_underlying(GlobalCommand::PLAY)] = LegacySlot{.channel_or_zone = 0, .note_or_cc = 255, .device = std::nullopt};
		slots[std::to_underlying(GlobalCommand::TRANSPOSE)] = LegacySlot{.channel_or_zone = 1, .note_or_cc = 255, .device = std::nullopt};
		import_flash(s, slots, std::nullopt);
		const auto commands = std::ranges::find(s.library, "Commands", &MappingsFile::name);
		expect(commands->mappings.bindings).to_equal(std::vector{command(GlobalCommand::TRANSPOSE,
		    MidiControl{.type = MidiControlType::Note, .channel = 1, .number = std::nullopt, .extras = {}})});
	});

	it("the import keeps a transpose slot's note, as main's slot keeps it", _ {
		MidiSettings s;
		std::array<LegacySlot, kGlobalCommandCount> slots{};
		std::ranges::fill(slots, unlearned());
		slots[std::to_underlying(GlobalCommand::TRANSPOSE)] = LegacySlot{.channel_or_zone = 1, .note_or_cc = 60, .device = std::nullopt};
		import_flash(s, slots, std::nullopt);
		const auto commands = std::ranges::find(s.library, "Commands", &MappingsFile::name);
		expect(commands->mappings.bindings).to_equal(std::vector{command(GlobalCommand::TRANSPOSE, note(1, 60))});
	});

	it("a command's control from a legacy slot: as the slot, nothing for another command's note-less slot", _ {
		expect(command_control_of_legacy(GlobalCommand::TRANSPOSE, 53, 1)).to_equal(std::optional{
		    MidiControl{.type = MidiControlType::ProgramChange, .channel = kUpperZoneChannel, .number = 1, .extras = {}}});
		expect(command_control_of_legacy(GlobalCommand::TRANSPOSE, 1, 255)).to_equal(std::optional{
		    MidiControl{.type = MidiControlType::Note, .channel = 1, .number = std::nullopt, .extras = {}}});
		expect(command_control_of_legacy(GlobalCommand::PLAY, 19, 255)).to_equal(std::optional<MidiControl>{});
		expect(command_control_of_legacy(GlobalCommand::PLAY, 19, 5)).to_equal(std::optional{cc(1, 5)});
		expect(command_control_of_legacy(GlobalCommand::PLAY, 255, 5)).to_equal(std::optional<MidiControl>{});
	});

	it("a slot's legacy encoding is control_of_legacy's inverse", _ {
		for (const MidiControl& c : {note(3, 60), cc(1, 4),
		                             MidiControl{.type = MidiControlType::ProgramChange, .channel = 2, .number = 7, .extras = {}},
		                             MidiControl{.type = MidiControlType::Note, .channel = kUpperZoneChannel, .number = std::nullopt, .extras = {}}}) {
			const LegacySlot legacy = legacy_slot(CommandSlot{.control = c, .device = kDin});
			expect(control_of_legacy(legacy.channel_or_zone, legacy.note_or_cc)).to_equal(std::optional{c});
			expect(legacy.device).to_equal(std::optional{kDin});
		}
		const LegacySlot none = legacy_slot(CommandSlot{});
		expect(none.channel_or_zone).to_equal(uint8_t{255});
		expect(none.note_or_cc).to_equal(uint8_t{255});
	});

	it("the import applies legacy follow settings only to an absent Follow.json", _ {
		std::array<LegacySlot, kGlobalCommandCount> slots{};
		std::ranges::fill(slots, unlearned());
		MidiFollowSettings legacy;
		legacy.kit_root_note = 50;
		MidiSettings absent;
		import_flash(absent, slots, legacy);
		expect(absent.follow.kit_root_note).to_equal(int32_t{50});
		MidiSettings loaded = store({}, {});
		import_flash(loaded, slots, legacy);
		expect(loaded.follow.kit_root_note).to_equal(int32_t{36});
		expect(loaded.follow.flash_imported).to_equal(true);
	});

	it("a reset keeps the import flag", _ {
		std::array<LegacySlot, kGlobalCommandCount> slots{};
		std::ranges::fill(slots, unlearned());
		MidiSettings s;
		import_flash(s, slots, std::nullopt);
		reset_follow(s);
		reset_devices(s, [](const MidiDeviceRef& d) { return MidiDeviceSettings{.device = d}; });
		unlearn_all_commands(s);
		expect(s.follow.flash_imported).to_equal(true);
	});

	it("the projection of an empty store equals the factory", _ {
		const MidiSettings s;
		const FollowCcs ccs = follow_ccs(s, kFactory);
		for (uint8_t n = 0; n < 128; ++n) {
			const std::optional<ParamTarget> sound_expected = n == 74 ? std::optional{engine_target(24)}
			                                                 : n == 71 ? std::optional{engine_target(25)}
			                                                           : std::nullopt;
			const std::optional<ParamTarget> global_expected = n == 91 ? std::optional{engine_target(40)} : std::nullopt;
			expect(param_on(ccs.sound, n)).to_equal(sound_expected);
			expect(param_on(ccs.global, n)).to_equal(global_expected);
		}
		for (const CommandSlot& c : command_slots(s, kFactory)) {
			expect(c.control).to_equal(std::optional<MidiControl>{});
		}
	});

	it("the resolver source names each device's stack by its index", _ {
		MidiSettings s = store({map("Commands", {}), map("Learned DIN", {})}, {"Commands"});
		s.devices.push_back(device("DIN", kDin, {"Learned DIN"}));
		const ResolverSource source = resolver_source(s);
		expect(source.devices).to_equal(std::vector{kDin});
		expect(source.device_stacks).to_equal(std::vector<std::vector<std::string>>{{"Learned DIN"}});
		expect(source.default_stack).to_equal(std::vector<std::string>{"Commands"});
		expect(source.library.size()).to_equal(size_t{2});
	});
});
// clang-format on

CPPSPEC_SPEC(midi_settings_projection)
