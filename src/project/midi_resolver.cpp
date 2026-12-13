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

#include "project/midi_resolver.h"

#include <algorithm>
#include <ranges>
#include <utility>

namespace deluge::project {
namespace {

constexpr uint8_t kCcChannelOffset = 18;
constexpr uint8_t kProgramChangeChannelOffset = 36;
constexpr uint8_t kLegacyNone = 255;
constexpr uint8_t kLegacyChannels = 18; ///< 16 channels and the two zones

/// One stack's binding of each target it binds, in first-seen order walking its maps top first.
using Layer = std::vector<std::pair<BindingTarget, std::optional<MidiControl>>>;

/// The map @p library names @p name, or nullptr.
const MidiMappings* find_map(std::span<const NamedMappings> library, const std::string& name) {
	const auto found = std::ranges::find(library, name, &NamedMappings::name);
	return found == library.end() ? nullptr : &found->mappings;
}

/// @p layer's binding of @p target, or nullptr when it binds none.
const std::optional<MidiControl>* find_in(const Layer& layer, const BindingTarget& target) {
	const auto found = std::ranges::find(layer, target, &Layer::value_type::first);
	return found == layer.end() ? nullptr : &found->second;
}

/// Adds each target of @p map that @p layer does not bind yet, with its first binding in @p map.
void add_map(Layer& layer, const MidiMappings& map) {
	for (const MidiBinding& binding : map.bindings) {
		if (find_in(layer, binding.target) == nullptr) {
			layer.emplace_back(binding.target, binding.control);
		}
	}
}

/// The maps of @p stack that the library holds, bottom first.
std::vector<const MidiMappings*> maps_of(std::span<const NamedMappings> library, std::span<const std::string> stack) {
	std::vector<const MidiMappings*> maps;
	for (const std::string& name : stack) {
		if (const MidiMappings* map = find_map(library, name)) {
			maps.push_back(map);
		}
	}
	return maps;
}

/// The layer @p maps make: each target's binding in the topmost map that binds it.
Layer layer_of(std::span<const MidiMappings* const> maps) {
	Layer layer;
	for (const MidiMappings* map : maps | std::views::reverse) {
		add_map(layer, *map);
	}
	return layer;
}

/// Lists each target of @p map that @p out does not list yet, with no controls.
void note_targets(std::vector<ResolvedTarget>& out, const MidiMappings& map) {
	for (const MidiBinding& binding : map.bindings) {
		if (std::ranges::find(out, binding.target, &ResolvedTarget::target) == out.end()) {
			out.push_back(ResolvedTarget{.target = binding.target, .devices = {}, .fallback = std::nullopt});
		}
	}
}

} // namespace

std::vector<ResolvedTarget> resolve(const ResolveInput& input) {
	const std::vector<const MidiMappings*> default_maps = maps_of(input.library, input.default_stack);
	std::vector<std::vector<const MidiMappings*>> device_maps;
	device_maps.reserve(input.device_stacks.size());
	for (const std::vector<std::string>& stack : input.device_stacks) {
		device_maps.push_back(maps_of(input.library, stack));
	}

	std::vector<ResolvedTarget> out;
	if (input.factory != nullptr) {
		note_targets(out, *input.factory);
	}
	for (const MidiMappings* map : default_maps) {
		note_targets(out, *map);
	}
	for (const std::vector<const MidiMappings*>& maps : device_maps) {
		for (const MidiMappings* map : maps) {
			note_targets(out, *map);
		}
	}

	Layer fallback = layer_of(default_maps);
	if (input.factory != nullptr) {
		add_map(fallback, *input.factory);
	}
	std::vector<Layer> devices;
	devices.reserve(device_maps.size());
	for (const std::vector<const MidiMappings*>& maps : device_maps) {
		devices.push_back(layer_of(maps));
	}

	for (ResolvedTarget& resolved : out) {
		if (const std::optional<MidiControl>* control = find_in(fallback, resolved.target)) {
			resolved.fallback = *control;
		}
		for (std::size_t device = 0; device < devices.size(); device++) {
			if (const std::optional<MidiControl>* control = find_in(devices[device], resolved.target)) {
				resolved.devices.push_back(DeviceControl{.device = device, .control = *control});
			}
		}
	}
	return out;
}

std::optional<MidiControl> control_in_force(const ResolvedTarget& target, std::span<const std::size_t> applying) {
	for (const std::size_t device : applying) {
		const auto found = std::ranges::find(target.devices, device, &DeviceControl::device);
		if (found != target.devices.end()) {
			return found->control;
		}
	}
	return target.fallback;
}

std::optional<MidiControl> control_of_legacy(uint8_t channel_or_zone, uint8_t note_or_cc) {
	if (channel_or_zone >= kProgramChangeChannelOffset + kLegacyChannels) {
		return std::nullopt;
	}
	MidiControl control;
	if (channel_or_zone >= kProgramChangeChannelOffset) {
		control.type = MidiControlType::ProgramChange;
		control.channel = channel_or_zone - kProgramChangeChannelOffset;
	}
	else if (channel_or_zone >= kCcChannelOffset) {
		control.type = MidiControlType::Cc;
		control.channel = channel_or_zone - kCcChannelOffset;
	}
	else {
		control.type = MidiControlType::Note;
		control.channel = channel_or_zone;
	}
	if (note_or_cc != kLegacyNone) {
		control.number = note_or_cc;
	}
	return control;
}

bool answers(const MidiControl& control, uint8_t channel_or_zone, uint8_t note_or_cc) {
	if (control.channel >= kLegacyChannels) {
		return false;
	}
	uint8_t legacy = control.channel;
	if (control.type == MidiControlType::Cc) {
		legacy += kCcChannelOffset;
	}
	else if (control.type == MidiControlType::ProgramChange) {
		legacy += kProgramChangeChannelOffset;
	}
	return legacy == channel_or_zone && (!control.number || *control.number == note_or_cc);
}

} // namespace deluge::project
