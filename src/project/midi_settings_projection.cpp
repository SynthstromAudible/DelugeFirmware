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

#include "project/midi_settings_projection.h"
#include "project/device_settings.h"
#include "project/midi_resolver.h"
#include "project/midi_settings.h"
#include "project/midi_settings_store.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <variant>
#include <vector>

namespace deluge::project {

namespace {

/// The old encoding's "none": no channel, or any number.
constexpr uint8_t kLegacyNone = 255;
/// The old encoding's offsets onto a CC's and a program change's channel (control_of_legacy()).
constexpr uint8_t kLegacyCcOffset = 18;
constexpr uint8_t kLegacyProgramChangeOffset = 36;

/// The map device-less imported commands go in.
constexpr std::string_view kCommands = "Commands";

[[nodiscard]] const MidiMappings* find_map(const MidiSettings& settings, std::string_view name) {
	const auto found = std::ranges::find(settings.library, name, &MappingsFile::name);
	return found != settings.library.end() ? &found->mappings : nullptr;
}

/// The follow-channel CC @p binding's control is, if it is one.
[[nodiscard]] std::optional<uint8_t> follow_cc(const MidiBinding& binding) {
	if (!binding.control.has_value()) {
		return std::nullopt;
	}
	const MidiControl& c = *binding.control;
	if (c.type != MidiControlType::Cc || c.channel != kFollowChannel || !c.number.has_value() || *c.number >= 128) {
		return std::nullopt;
	}
	return c.number;
}

/// Puts @p name at the bottom of @p stack when it isn't in it. Whether it was put.
bool put_at_bottom(std::vector<std::string>& stack, std::string_view name) {
	if (std::ranges::find(stack, name) != stack.end()) {
		return false;
	}
	stack.insert(stack.begin(), std::string{name});
	return true;
}

/// The map that names each param, by target_key(): the topmost default-stack map naming it. A param absent here is
/// the factory's.
using Owners = std::unordered_map<uint64_t, const MidiMappings*>;

[[nodiscard]] Owners param_owners(const MidiSettings& settings) {
	Owners owner;
	for (const std::string& name : std::views::reverse(settings.follow.mappings)) {
		const MidiMappings* map = find_map(settings, name);
		if (map == nullptr) {
			continue;
		}
		for (const MidiBinding& binding : map->bindings) {
			if (std::holds_alternative<ParamBindingTarget>(binding.target)) {
				owner.try_emplace(target_key(binding.target), map);
			}
		}
	}
	return owner;
}

} // namespace

ResolveInput ResolverSource::input(const MidiMappings* factory) const {
	return ResolveInput{
	    .library = library, .device_stacks = device_stacks, .default_stack = default_stack, .factory = factory};
}

ResolverSource resolver_source(const MidiSettings& settings) {
	ResolverSource source;
	source.library.reserve(settings.library.size());
	for (const MappingsFile& file : settings.library) {
		source.library.push_back(NamedMappings{.name = file.name, .mappings = file.mappings});
	}
	source.device_stacks.reserve(settings.devices.size());
	source.devices.reserve(settings.devices.size());
	for (const DeviceFile& file : settings.devices) {
		source.device_stacks.push_back(file.settings.mappings);
		source.devices.push_back(file.settings.device);
	}
	source.default_stack = settings.follow.mappings;
	return source;
}

std::array<CommandSlot, kGlobalCommandCount> command_slots(const MidiSettings& settings, const MidiMappings& factory) {
	const ResolverSource source = resolver_source(settings);
	std::array<CommandSlot, kGlobalCommandCount> slots{};
	for (const ResolvedTarget& resolved : resolve(source.input(&factory))) {
		const auto* command = std::get_if<CommandBindingTarget>(&resolved.target);
		if (command == nullptr || std::to_underlying(command->command) >= kGlobalCommandCount) {
			continue;
		}
		CommandSlot& slot = slots[std::to_underlying(command->command)];
		if (resolved.fallback.has_value()) {
			slot = CommandSlot{.control = resolved.fallback, .device = std::nullopt};
			continue;
		}
		const auto bound =
		    std::ranges::find_if(resolved.devices, [](const DeviceControl& d) { return d.control.has_value(); });
		if (bound != resolved.devices.end()) {
			slot = CommandSlot{.control = bound->control, .device = source.devices[bound->device]};
		}
	}
	return slots;
}

FollowCcs follow_ccs(const MidiSettings& settings, const MidiMappings& factory) {
	const Owners owner = param_owners(settings);
	const std::vector<std::string>& stack = settings.follow.mappings;

	FollowCcs ccs;
	const auto apply = [&](const MidiMappings& map, const MidiMappings* layer) {
		for (const MidiBinding& binding : map.bindings) {
			const auto* param = std::get_if<ParamBindingTarget>(&binding.target);
			const std::optional<uint8_t> cc = follow_cc(binding);
			if (param == nullptr || !cc.has_value()) {
				continue;
			}
			const auto found = owner.find(target_key(binding.target));
			if ((found == owner.end() ? nullptr : found->second) != layer) {
				continue;
			}
			auto& table = param->scope == ParamScope::Sound ? ccs.sound : ccs.global;
			table[*cc] = param->param;
			ccs.written.push_back(FollowCc{.cc = *cc, .param = param->param, .scope = param->scope});
		}
	};
	apply(factory, nullptr);
	for (const std::string& name : stack) {
		if (const MidiMappings* map = find_map(settings, name); map != nullptr) {
			apply(*map, map);
		}
	}
	return ccs;
}

LegacySlot legacy_slot(const CommandSlot& slot) {
	LegacySlot legacy{.channel_or_zone = kLegacyNone, .note_or_cc = kLegacyNone, .device = slot.device};
	if (!slot.control.has_value()) {
		return legacy;
	}
	const MidiControl& c = *slot.control;
	uint8_t offset = 0;
	switch (c.type) {
	case MidiControlType::Note:
		break;
	case MidiControlType::Cc:
		offset = kLegacyCcOffset;
		break;
	case MidiControlType::ProgramChange:
		offset = kLegacyProgramChangeOffset;
		break;
	}
	legacy.channel_or_zone = static_cast<uint8_t>(c.channel + offset);
	legacy.note_or_cc = c.number.value_or(kLegacyNone);
	return legacy;
}

std::optional<MidiControl> command_control_of_legacy(GlobalCommand command, uint8_t channel_or_zone,
                                                     uint8_t note_or_cc) {
	std::optional<MidiControl> control = control_of_legacy(channel_or_zone, note_or_cc);
	if (!control.has_value()) {
		return std::nullopt;
	}
	if (!control->number.has_value() && command != GlobalCommand::TRANSPOSE) {
		return std::nullopt; // only transpose takes a whole channel: any other command with no note answers nothing
	}
	return control;
}

void import_flash(MidiSettings& settings, std::span<const LegacySlot, kGlobalCommandCount> slots,
                  const std::optional<MidiFollowSettings>& legacy_follow) {
	for (size_t i = 0; i < slots.size(); ++i) {
		const LegacySlot& legacy = slots[i];
		const auto command = static_cast<GlobalCommand>(i);
		const std::optional<MidiControl> control =
		    command_control_of_legacy(command, legacy.channel_or_zone, legacy.note_or_cc);
		if (!control.has_value()) {
			continue;
		}
		std::string name{kCommands};
		if (legacy.device.has_value()) {
			DeviceFile& device = device_file(settings, *legacy.device);
			name = "Learned " + device.label;
			if (put_at_bottom(device.settings.mappings, name)) {
				device.dirty = true;
			}
		}
		else if (put_at_bottom(settings.follow.mappings, name)) {
			settings.follow_dirty = true;
		}
		MappingsFile& map = mappings_file(settings, name);
		map.mappings.bindings.push_back(
		    MidiBinding{.control = control, .target = CommandBindingTarget{.command = command}, .extras = {}});
		map.dirty = true;
	}
	if (legacy_follow.has_value() && settings.follow_state == FileState::Absent) {
		set_follow(settings, *legacy_follow);
	}
	settings.follow.flash_imported = true;
	settings.follow_dirty = true;
}

} // namespace deluge::project
