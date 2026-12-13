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

#include "io/midi/midi_settings_adapter.h"

#include "io/midi/learned_midi.h"
#include "io/midi/midi_follow.h"
#include "project/device_settings.h"

#include <algorithm>
#include <cstddef>
#include <iterator>
#include <optional>
#include <string>

namespace project = deluge::project;

namespace {

constexpr uint8_t kNoNumber = 255;

project::MidiBinding followBinding(uint8_t cc, project::ParamTarget param, project::ParamScope scope) {
	return project::MidiBinding{.control = project::MidiControl{.type = project::MidiControlType::Cc,
	                                                            .channel = project::kFollowChannel,
	                                                            .number = cc,
	                                                            .extras = {}},
	                            .target = project::ParamBindingTarget{.param = param, .scope = scope},
	                            .extras = {}};
}

/// Binds each CC's param of @p table in @p follow, the first CC of a param only; the rest go to @p extras.
void addFollowTable(project::MidiMappings& follow, std::vector<ExtraFollowCc>& extras,
                    std::span<const std::optional<project::ParamTarget>> table, project::ParamScope scope) {
	for (size_t cc = 0; cc < table.size(); cc++) {
		if (!table[cc]) {
			continue;
		}
		const project::ParamBindingTarget target{.param = *table[cc], .scope = scope};
		const bool bound = std::ranges::any_of(follow.bindings, [&target](const project::MidiBinding& b) {
			return b.target == project::BindingTarget{target};
		});
		if (bound) {
			extras.push_back(ExtraFollowCc{.target = target, .cc = static_cast<uint8_t>(cc)});
		}
		else {
			follow.bindings.push_back(followBinding(static_cast<uint8_t>(cc), target.param, scope));
		}
	}
}

} // namespace

AdaptedSettings adaptEngineSettings(std::span<const LearnedMIDI> commands, const MidiFollow& follow) {
	AdaptedSettings out;
	out.library.push_back(project::NamedMappings{.name = "Commands", .mappings = {}});
	const size_t count = std::min(commands.size(), project::kGlobalCommandCount);
	for (size_t c = 0; c < count; c++) {
		const LearnedMIDI& slot = commands[c];
		const auto command = static_cast<project::GlobalCommand>(c);
		const bool whole_channel = command == project::GlobalCommand::TRANSPOSE;
		if (!whole_channel && slot.noteOrCC == kNoNumber) {
			continue;
		}
		std::optional<project::MidiControl> control = project::control_of_legacy(slot.channelOrZone, slot.noteOrCC);
		if (!control) {
			continue;
		}
		if (whole_channel) {
			control->number.reset();
		}
		const project::MidiBinding binding{
		    .control = control, .target = project::CommandBindingTarget{.command = command}, .extras = {}};
		if (slot.cable == nullptr) {
			out.library.front().mappings.bindings.push_back(binding);
			continue;
		}
		const AdaptedDevice device{.cable = slot.cable, .any_port = slot.any_port};
		auto found = std::ranges::find(out.devices, device);
		if (found == out.devices.end()) {
			const std::string name = "Commands " + std::to_string(out.devices.size() + 1);
			out.devices.push_back(device);
			out.device_stacks.push_back({name});
			out.library.push_back(project::NamedMappings{.name = name, .mappings = {}});
			found = std::prev(out.devices.end());
		}
		const std::string& name = out.device_stacks[static_cast<size_t>(found - out.devices.begin())].front();
		std::ranges::find(out.library, name, &project::NamedMappings::name)->mappings.bindings.push_back(binding);
	}

	project::MidiMappings follow_map;
	addFollowTable(follow_map, out.extra_follow_ccs, follow.ccToSoundTarget, project::ParamScope::Sound);
	addFollowTable(follow_map, out.extra_follow_ccs, follow.ccToGlobalTarget, project::ParamScope::Global);
	for (const project::MidiBinding& factory : factoryFollowMappings().bindings) {
		const bool held = std::ranges::any_of(
		    follow_map.bindings, [&factory](const project::MidiBinding& b) { return b.target == factory.target; });
		if (!held) {
			follow_map.bindings.push_back(
			    project::MidiBinding{.control = std::nullopt, .target = factory.target, .extras = {}});
		}
	}
	out.library.push_back(project::NamedMappings{.name = "Follow", .mappings = std::move(follow_map)});
	out.default_stack = {"Commands", "Follow"};
	return out;
}
