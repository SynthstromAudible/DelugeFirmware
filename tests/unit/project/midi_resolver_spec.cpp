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
#include "project/midi_resolver.h"
#include "project/midi_settings.h"
#include "project/param_address.h"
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

MidiControl control(MidiControlType type, uint8_t channel, std::optional<uint8_t> number) {
	return MidiControl{.type = type, .channel = channel, .number = number, .extras = {}};
}

MidiControl cc(uint8_t channel, uint8_t number) {
	return control(MidiControlType::Cc, channel, number);
}

BindingTarget command(GlobalCommand c) {
	return CommandBindingTarget{.command = c};
}

BindingTarget param(uint32_t id) {
	return ParamBindingTarget{.param = engine_target(id), .scope = ParamScope::Sound};
}

MidiBinding binding(BindingTarget target, std::optional<MidiControl> c) {
	return MidiBinding{.control = c, .target = target, .extras = {}};
}

NamedMappings named(std::string name, std::vector<MidiBinding> bindings) {
	return NamedMappings{.name = std::move(name),
	                     .mappings = MidiMappings{.bindings = std::move(bindings), .extras = {}}};
}

/// The resolved entry for @p target, or an empty one naming it with "(missing)" as its only device's control.
ResolvedTarget find(const std::vector<ResolvedTarget>& all, const BindingTarget& target) {
	const auto found = std::ranges::find(all, target, &ResolvedTarget::target);
	if (found == all.end()) {
		return ResolvedTarget{.target = target,
		                      .devices = {DeviceControl{.device = 999, .control = std::nullopt}},
		                      .fallback = std::nullopt};
	}
	return *found;
}

ResolvedTarget resolved(BindingTarget target, std::vector<DeviceControl> devices, std::optional<MidiControl> fallback) {
	return ResolvedTarget{.target = target, .devices = std::move(devices), .fallback = fallback};
}

const BindingTarget kPlay = command(GlobalCommand::PLAY);
const BindingTarget kRecord = command(GlobalCommand::RECORD);

} // namespace

// clang-format off
describe midi_resolver("the MIDI resolver", ${
	it("takes each target's binding from the topmost map that binds it", _ {
		const std::array library{named("Base", {binding(kPlay, cc(0, 20))}),
		                         named("Top", {binding(kPlay, cc(0, 21)), binding(kRecord, cc(0, 22))})};
		const std::array<std::string, 2> stack{"Base", "Top"};
		const auto all = resolve(ResolveInput{.library = library, .device_stacks = {}, .default_stack = stack,
		                                      .factory = nullptr});
		expect(find(all, kPlay)).to_equal(resolved(kPlay, {}, cc(0, 21)));
		expect(find(all, kRecord)).to_equal(resolved(kRecord, {}, cc(0, 22)));
	});

	it("lets a map unbind a lower map's or the factory's binding", _ {
		const MidiMappings factory{.bindings = {binding(param(7), cc(kFollowChannel, 74))}, .extras = {}};
		const std::array library{named("Mine", {binding(param(7), std::nullopt)})};
		const std::array<std::string, 1> stack{"Mine"};
		const auto all = resolve(ResolveInput{.library = library, .device_stacks = {}, .default_stack = stack,
		                                      .factory = &factory});
		expect(find(all, param(7))).to_equal(resolved(param(7), {}, std::nullopt));
		const auto plain = resolve(ResolveInput{.library = {}, .device_stacks = {}, .default_stack = {},
		                                        .factory = &factory});
		expect(find(plain, param(7))).to_equal(resolved(param(7), {}, cc(kFollowChannel, 74)));
	});

	it("within a map, takes a target's first binding", _ {
		const std::array library{named("Twice", {binding(kPlay, cc(0, 20)), binding(kPlay, cc(0, 21))})};
		const std::array<std::string, 1> stack{"Twice"};
		const auto all = resolve(ResolveInput{.library = library, .device_stacks = {}, .default_stack = stack,
		                                      .factory = nullptr});
		expect(find(all, kPlay)).to_equal(resolved(kPlay, {}, cc(0, 20)));
	});

	it("puts a device's stack over the default stack, per target", _ {
		const std::array library{named("Device", {binding(kPlay, cc(0, 30))}),
		                         named("Default", {binding(kPlay, cc(0, 20)), binding(kRecord, cc(0, 22))})};
		const std::array<std::vector<std::string>, 1> devices{std::vector<std::string>{"Device"}};
		const std::array<std::string, 1> stack{"Default"};
		const auto all = resolve(ResolveInput{.library = library, .device_stacks = devices, .default_stack = stack,
		                                      .factory = nullptr});
		const std::array<std::size_t, 1> device0{0};
		expect(control_in_force(find(all, kPlay), device0)).to_equal(std::optional{cc(0, 30)});
		expect(control_in_force(find(all, kPlay), {})).to_equal(std::optional{cc(0, 20)});
		expect(control_in_force(find(all, kRecord), device0)).to_equal(std::optional{cc(0, 22)});
	});

	it("takes the first applying device's binding when several apply, an unbinding included", _ {
		const std::array library{named("Zero", {binding(kPlay, cc(0, 30))}), named("One", {binding(kPlay, std::nullopt)})};
		const std::array<std::vector<std::string>, 2> devices{std::vector<std::string>{"Zero"},
		                                                      std::vector<std::string>{"One"}};
		const auto all = resolve(ResolveInput{.library = library, .device_stacks = devices, .default_stack = {},
		                                      .factory = nullptr});
		const std::array<std::size_t, 2> one_first{1, 0};
		const std::array<std::size_t, 2> zero_first{0, 1};
		expect(control_in_force(find(all, kPlay), one_first)).to_equal(std::optional<MidiControl>{});
		expect(control_in_force(find(all, kPlay), zero_first)).to_equal(std::optional{cc(0, 30)});
	});

	it("skips a stack name the library lacks", _ {
		const std::array library{named("Here", {binding(kPlay, cc(0, 20))})};
		const std::array<std::string, 2> stack{"Here", "Gone"};
		const auto all = resolve(ResolveInput{.library = library, .device_stacks = {}, .default_stack = stack,
		                                      .factory = nullptr});
		expect(find(all, kPlay)).to_equal(resolved(kPlay, {}, cc(0, 20)));
	});

	it("lists targets in first-seen order: the factory, the default stack bottom first, then the devices", _ {
		const MidiMappings factory{.bindings = {binding(param(1), cc(kFollowChannel, 1))}, .extras = {}};
		const std::array library{named("Low", {binding(param(2), cc(0, 2))}), named("High", {binding(param(3), cc(0, 3))}),
		                         named("Dev", {binding(param(4), cc(0, 4))})};
		const std::array<std::vector<std::string>, 1> devices{std::vector<std::string>{"Dev"}};
		const std::array<std::string, 2> stack{"Low", "High"};
		const auto all = resolve(ResolveInput{.library = library, .device_stacks = devices, .default_stack = stack,
		                                      .factory = &factory});
		std::vector<MidiBinding> order; // each target as a binding with no control, so a mismatch prints
		for (const ResolvedTarget& r : all) {
			order.push_back(binding(r.target, std::nullopt));
		}
		expect(order).to_equal(std::vector{binding(param(1), std::nullopt), binding(param(2), std::nullopt),
		                                   binding(param(3), std::nullopt), binding(param(4), std::nullopt)});
	});

	it("reads today's channel encoding", _ {
		expect(control_of_legacy(3, 60)).to_equal(std::optional{control(MidiControlType::Note, 3, 60)});
		expect(control_of_legacy(16, 60)).to_equal(std::optional{control(MidiControlType::Note, kLowerZoneChannel, 60)});
		expect(control_of_legacy(18 + 3, 74)).to_equal(std::optional{cc(3, 74)});
		expect(control_of_legacy(18 + 17, 1)).to_equal(std::optional{cc(kUpperZoneChannel, 1)});
		expect(control_of_legacy(36 + 9, 5)).to_equal(std::optional{control(MidiControlType::ProgramChange, 9, 5)});
		expect(control_of_legacy(3, 255)).to_equal(std::optional{control(MidiControlType::Note, 3, std::nullopt)});
		expect(control_of_legacy(255, 60)).to_equal(std::optional<MidiControl>{});
		expect(control_of_legacy(54, 60)).to_equal(std::optional<MidiControl>{});
	});

	it("answers a message as today's slot matching does", _ {
		expect(answers(control(MidiControlType::Note, 3, 60), 3, 60)).to_equal(true);
		expect(answers(control(MidiControlType::Note, 3, 60), 3, 61)).to_equal(false);
		expect(answers(control(MidiControlType::Note, 3, std::nullopt), 3, 61)).to_equal(true);
		expect(answers(cc(3, 74), 3, 74)).to_equal(false);
		expect(answers(cc(3, 74), 18 + 3, 74)).to_equal(true);
		expect(answers(control(MidiControlType::ProgramChange, 9, 5), 36 + 9, 5)).to_equal(true);
		expect(answers(cc(kFollowChannel, 74), 18 + 18, 74)).to_equal(false);
	});
});
// clang-format on

CPPSPEC_SPEC(midi_resolver)
