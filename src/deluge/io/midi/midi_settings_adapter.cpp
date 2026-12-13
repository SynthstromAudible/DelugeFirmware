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
#include <numeric>
#include <optional>
#include <string>
#include <utility>
#include <vector>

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

/// One CC of a follow table: the param it follows and its key.
struct Followed {
	uint64_t key;
	uint8_t cc;
	project::ParamBindingTarget target;
};

/// Every CC of @p sound then @p global that follows a param, in CC order.
std::vector<Followed> followedOf(std::span<const std::optional<project::ParamTarget>> sound,
                                 std::span<const std::optional<project::ParamTarget>> global) {
	std::vector<Followed> out;
	out.reserve(sound.size() + global.size());
	for (const auto [table, scope] :
	     {std::pair{sound, project::ParamScope::Sound}, std::pair{global, project::ParamScope::Global}}) {
		for (size_t cc = 0; cc < table.size(); cc++) {
			if (table[cc]) {
				const project::ParamBindingTarget target{.param = *table[cc], .scope = scope};
				out.push_back(
				    Followed{.key = project::target_key(target), .cc = static_cast<uint8_t>(cc), .target = target});
			}
		}
	}
	return out;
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

	// a param's first CC binds it; the tables' later CCs for it go to extra_follow_ccs
	const std::vector<Followed> followed = followedOf(follow.ccToSoundTarget, follow.ccToGlobalTarget);
	std::vector<uint64_t> held;
	held.reserve(followed.size());
	project::MidiMappings follow_map;
	follow_map.bindings.reserve(followed.size() + factoryFollowMappings().bindings.size());
	std::vector<size_t> order(followed.size());
	std::iota(order.begin(), order.end(), size_t{0});
	std::ranges::stable_sort(order, {}, [&followed](size_t i) { return followed[i].key; });
	std::vector<bool> first(followed.size(), false);
	for (size_t i = 0; i < order.size(); i++) {
		if (i == 0 || followed[order[i]].key != followed[order[i - 1]].key) {
			first[order[i]] = true;
			held.push_back(followed[order[i]].key);
		}
	}
	for (size_t i = 0; i < followed.size(); i++) {
		if (first[i]) {
			follow_map.bindings.push_back(
			    followBinding(followed[i].cc, followed[i].target.param, followed[i].target.scope));
		}
		else {
			out.extra_follow_ccs.push_back(ExtraFollowCc{.target = followed[i].target, .cc = followed[i].cc});
		}
	}
	// every factory param the tables no longer name is unbound, so the factory map does not bring it back
	for (const project::MidiBinding& factory : factoryFollowMappings().bindings) {
		if (!std::ranges::binary_search(held, project::target_key(factory.target))) {
			follow_map.bindings.push_back(
			    project::MidiBinding{.control = std::nullopt, .target = factory.target, .extras = {}});
		}
	}
	out.library.push_back(project::NamedMappings{.name = "Follow", .mappings = std::move(follow_map)});
	out.default_stack = {"Commands", "Follow"};
	return out;
}
