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
#include "project/midi_settings.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <ranges>
#include <span>
#include <string>
#include <utility>
#include <variant>
#include <vector>

namespace deluge::project {
namespace {

constexpr uint8_t kCcChannelOffset = 18;
constexpr uint8_t kProgramChangeChannelOffset = 36;
constexpr uint8_t kLegacyNone = 255;
constexpr uint8_t kLegacyChannels = 18; ///< 16 channels and the two zones

/// A target's key and its binding in a layer.
struct Entry {
	uint64_t key;
	const MidiBinding* binding;
};

/// One stack's binding of each target it binds: sorted by key, one entry per key.
using Layer = std::vector<Entry>;

/// The map @p library names @p name, or nullptr.
const MidiMappings* find_map(std::span<const NamedMappings> library, const std::string& name) {
	const auto found = std::ranges::find(library, name, &NamedMappings::name);
	return found == library.end() ? nullptr : &found->mappings;
}

/// @p layer's binding of the target keyed @p key, or nullptr when it binds none.
const MidiBinding* find_in(const Layer& layer, uint64_t key) {
	const auto found = std::ranges::lower_bound(layer, key, {}, &Entry::key);
	return found != layer.end() && found->key == key ? found->binding : nullptr;
}

/// The maps of @p stack that the library holds, bottom first.
std::vector<const MidiMappings*> maps_of(std::span<const NamedMappings> library, std::span<const std::string> stack) {
	std::vector<const MidiMappings*> maps;
	maps.reserve(stack.size());
	for (const std::string& name : stack) {
		if (const MidiMappings* map = find_map(library, name)) {
			maps.push_back(map);
		}
	}
	return maps;
}

/// The layer @p maps make, @p maps in precedence order: each target's first binding in the first map that binds it.
Layer layer_of(std::span<const MidiMappings* const> maps) {
	Layer layer;
	std::size_t count = 0;
	for (const MidiMappings* map : maps) {
		count += map->bindings.size();
	}
	layer.reserve(count);
	for (const MidiMappings* map : maps) {
		for (const MidiBinding& binding : map->bindings) {
			layer.push_back(Entry{.key = target_key(binding.target), .binding = &binding});
		}
	}
	// stable: within one key the first in precedence order stays first, and unique keeps it
	std::ranges::stable_sort(layer, {}, &Entry::key);
	const auto [first, last] = std::ranges::unique(layer, {}, &Entry::key);
	layer.erase(first, last);
	return layer;
}

/// @p maps (bottom first) in precedence order: top first.
std::vector<const MidiMappings*> top_first(std::span<const MidiMappings* const> maps) {
	return {maps.rbegin(), maps.rend()};
}

} // namespace

uint64_t target_key(const BindingTarget& target) {
	constexpr uint64_t kCommandBit = uint64_t{1} << 63;
	constexpr int kScopeShift = 48;
	constexpr int kSpaceShift = 40;
	if (const auto* command = std::get_if<CommandBindingTarget>(&target)) {
		return kCommandBit | std::to_underlying(command->command);
	}
	const auto& param = std::get<ParamBindingTarget>(target);
	return (uint64_t{std::to_underlying(param.scope)} << kScopeShift)
	       | (uint64_t{std::to_underlying(param.param.space)} << kSpaceShift) | param.param.id.value;
}

std::vector<ResolvedTarget> resolve(const ResolveInput& input) {
	const std::vector<const MidiMappings*> default_maps = maps_of(input.library, input.default_stack);
	std::vector<std::vector<const MidiMappings*>> device_maps;
	device_maps.reserve(input.device_stacks.size());
	for (const std::vector<std::string>& stack : input.device_stacks) {
		device_maps.push_back(maps_of(input.library, stack));
	}

	// every target, in first-seen order: the factory, the default stack bottom first, each device's stack bottom first
	std::vector<const MidiMappings*> seen_order;
	if (input.factory != nullptr) {
		seen_order.push_back(input.factory);
	}
	seen_order.insert(seen_order.end(), default_maps.begin(), default_maps.end());
	for (const std::vector<const MidiMappings*>& maps : device_maps) {
		seen_order.insert(seen_order.end(), maps.begin(), maps.end());
	}
	Layer seen = layer_of(seen_order); // each target's first sighting
	std::ranges::sort(seen, {}, [](const Entry& e) { return e.binding; });
	// bindings sit in their maps' vectors, so pointer order is not sighting order across maps: order by sighting
	std::vector<const MidiBinding*> sightings;
	for (const MidiMappings* map : seen_order) {
		for (const MidiBinding& binding : map->bindings) {
			sightings.push_back(&binding);
		}
	}
	std::vector<ResolvedTarget> out;
	out.reserve(seen.size());
	for (const MidiBinding* binding : sightings) {
		if (std::ranges::binary_search(seen, binding, {}, [](const Entry& e) { return e.binding; })) {
			out.push_back(ResolvedTarget{.target = binding->target, .devices = {}, .fallback = std::nullopt});
		}
	}

	std::vector<const MidiMappings*> fallback_maps = top_first(default_maps);
	if (input.factory != nullptr) {
		fallback_maps.push_back(input.factory);
	}
	const Layer fallback = layer_of(fallback_maps);
	std::vector<Layer> devices;
	devices.reserve(device_maps.size());
	for (const std::vector<const MidiMappings*>& maps : device_maps) {
		devices.push_back(layer_of(top_first(maps)));
	}

	for (ResolvedTarget& resolved : out) {
		const uint64_t key = target_key(resolved.target);
		if (const MidiBinding* binding = find_in(fallback, key)) {
			resolved.fallback = binding->control;
		}
		for (std::size_t device = 0; device < devices.size(); device++) {
			if (const MidiBinding* binding = find_in(devices[device], key)) {
				resolved.devices.push_back(DeviceControl{.device = device, .control = binding->control});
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
