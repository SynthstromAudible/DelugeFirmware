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

#include "project/midi_settings_store.h"
#include "project/device_settings.h"
#include "project/midi_device_ref.h"
#include "project/midi_settings.h"

#include <algorithm>
#include <cstddef>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

namespace deluge::project {

namespace {

/// The characters a FAT file name can't hold.
constexpr std::string_view kNotInFileNames = R"("*/:<>?\|)";

/// The prefix of the map a learn makes when the stack in force has none.
constexpr std::string_view kLearned = "Learned";

[[nodiscard]] bool refused_in_file_names(char c) {
	return static_cast<unsigned char>(c) < 0x20 || kNotInFileNames.contains(c);
}

[[nodiscard]] std::string file_safe(std::string_view text) {
	std::string safe{text};
	std::ranges::replace_if(safe, &refused_in_file_names, '_');
	if (!safe.empty() && (safe.back() == '.' || safe.back() == ' ')) {
		safe.back() = '_'; // FAT drops a trailing dot or space, and the file would be another's
	}
	return safe;
}

/// The device's name before any collision suffix.
[[nodiscard]] std::string base_label(const MidiDeviceRef& device) {
	return std::visit(
	    [](const auto& d) -> std::string {
		    using D = std::decay_t<decltype(d)>;
		    if constexpr (std::is_same_v<D, MidiDin>) {
			    return "DIN";
		    }
		    else if constexpr (std::is_same_v<D, MidiUsbUpstream>) {
			    switch (d.port) {
			    case 2:
				    return "USB MPE";
			    case 3:
				    return "USB SysEx";
			    default:
				    return "USB MIDI";
			    }
		    }
		    else {
			    std::string label = file_safe(d.name);
			    if (d.port.has_value()) {
				    label += " port " + std::to_string(*d.port);
			    }
			    return label;
		    }
	    },
	    device);
}

[[nodiscard]] bool is_command(const MidiBinding& binding, std::optional<GlobalCommand> command = std::nullopt) {
	const auto* target = std::get_if<CommandBindingTarget>(&binding.target);
	return target != nullptr && (!command.has_value() || target->command == *command);
}

/// Removes the bindings @p drop picks from @p file, marking it dirty when any went.
template <typename Drop>
void drop_bindings(MappingsFile& file, Drop drop) {
	if (std::erase_if(file.mappings.bindings, drop) != 0) {
		file.dirty = true;
	}
}

/// @p into's fields set from @p from, keeping the keys a newer firmware wrote that @p into holds.
void keep_extras_assign(MidiConnection& into, MidiConnection from) {
	from.extras = std::move(into.extras);
	into = std::move(from);
}

void keep_extras_assign(MidiZones& into, MidiZones from) {
	from.in.extras = std::move(into.in.extras);
	from.out.extras = std::move(into.out.extras);
	from.extras = std::move(into.extras);
	into = std::move(from);
}

} // namespace

MappingsFile& mappings_file(MidiSettings& settings, std::string_view name) {
	const auto found = std::ranges::find(settings.library, name, &MappingsFile::name);
	if (found != settings.library.end()) {
		return *found;
	}
	return settings.library.emplace_back(MappingsFile{.name = std::string{name}, .mappings = {}});
}

DeviceFile& device_file(MidiSettings& settings, const MidiDeviceRef& device) {
	const auto found =
	    std::ranges::find_if(settings.devices, [&](const DeviceFile& d) { return d.settings.device == device; });
	if (found != settings.devices.end()) {
		return *found;
	}
	DeviceFile& made = settings.devices.emplace_back();
	made.label = device_label(device, std::span{settings.devices}.first(settings.devices.size() - 1));
	made.settings.device = device;
	made.dirty = true;
	return made;
}

bool is_file_name(std::string_view name) {
	return !name.empty() && name.back() != '.' && name.back() != ' '
	       && std::ranges::none_of(name, &refused_in_file_names);
}

std::string device_label(const MidiDeviceRef& device, std::span<const DeviceFile> taken) {
	const std::string base = base_label(device);
	const auto is_taken = [&](std::string_view label) {
		return std::ranges::any_of(taken, [&](const DeviceFile& f) { return f.label == label; });
	};
	std::string label = base;
	for (int suffix = 2; is_taken(label); ++suffix) {
		label = base + " (" + std::to_string(suffix) + ")";
	}
	return label;
}

bool is_default(const DeviceFile& file, FactoryDevice factory) {
	return file.settings == factory(file.settings.device);
}

void learn_command(MidiSettings& settings, GlobalCommand command, MidiControl control,
                   std::optional<MidiDeviceRef> from, bool differentiating) {
	unlearn_command(settings, command);

	std::vector<std::string>* stack = &settings.follow.mappings;
	std::string made = std::string{kLearned};
	bool* stack_dirty = &settings.follow_dirty;
	if (differentiating && from.has_value()) {
		DeviceFile& device = device_file(settings, *from);
		stack = &device.settings.mappings;
		made += " " + device.label;
		stack_dirty = &device.dirty;
	}
	if (stack->empty()) {
		stack->push_back(made);
		*stack_dirty = true;
	}
	MappingsFile& top = mappings_file(settings, stack->back());
	top.mappings.bindings.push_back(
	    MidiBinding{.control = control, .target = CommandBindingTarget{.command = command}, .extras = {}});
	top.dirty = true;
}

void unlearn_command(MidiSettings& settings, GlobalCommand command) {
	for (MappingsFile& file : settings.library) {
		drop_bindings(file, [&](const MidiBinding& b) { return is_command(b, command); });
	}
}

void reset_follow(MidiSettings& settings) {
	MidiFollowSettings reset;
	reset.mappings = std::move(settings.follow.mappings);
	reset.flash_imported = settings.follow.flash_imported;
	reset.legacy_notice_shown = settings.follow.legacy_notice_shown;
	reset.extras = std::move(settings.follow.extras);
	if (reset != settings.follow) {
		settings.follow_dirty = true;
	}
	settings.follow = std::move(reset);
	for (const std::string& name : settings.follow.mappings) {
		const auto found = std::ranges::find(settings.library, name, &MappingsFile::name);
		if (found != settings.library.end()) {
			drop_bindings(*found,
			              [](const MidiBinding& b) { return std::holds_alternative<ParamBindingTarget>(b.target); });
		}
	}
}

void reset_devices(MidiSettings& settings, FactoryDevice factory) {
	for (DeviceFile& file : settings.devices) {
		const MidiDeviceSettings f = factory(file.settings.device);
		set_device(settings, file.settings.device, f.connection, f.zones);
	}
}

void unlearn_all_commands(MidiSettings& settings) {
	for (MappingsFile& file : settings.library) {
		drop_bindings(file, [](const MidiBinding& b) { return is_command(b); });
	}
}

void set_device(MidiSettings& settings, const MidiDeviceRef& device, const MidiConnection& connection,
                const MidiZones& zones) {
	DeviceFile& file = device_file(settings, device);
	const MidiDeviceSettings before = file.settings;
	keep_extras_assign(file.settings.connection, connection);
	keep_extras_assign(file.settings.zones, zones);
	if (file.settings != before) {
		file.dirty = true;
	}
}

void set_follow(MidiSettings& settings, const MidiFollowSettings& flat) {
	MidiFollowSettings next = flat;
	next.mappings = settings.follow.mappings;
	next.flash_imported = settings.follow.flash_imported;
	next.legacy_notice_shown = settings.follow.legacy_notice_shown;
	next.extras = settings.follow.extras;
	next.feedback.extras = settings.follow.feedback.extras;
	for (size_t i = 0; i < next.channels.size(); ++i) {
		std::optional<FollowChannel>& into = next.channels[i];
		const std::optional<FollowChannel>& held = settings.follow.channels[i];
		if (into.has_value() && held.has_value()) {
			into->extras = held->extras;
		}
	}
	if (next != settings.follow) {
		settings.follow = std::move(next);
		settings.follow_dirty = true;
	}
}

} // namespace deluge::project
