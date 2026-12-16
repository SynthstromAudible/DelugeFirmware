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
/// @brief Specs that set learned commands or follow CCs do it through the MIDI settings store, which dispatch reads;
///        the engine's slots and CC tables are its caches.

#pragma once

#include "io/file.hpp"
#include "io/midi/learned_midi.h"
#include "io/midi/midi_engine.h"
#include "io/midi/midi_follow.h"
#include "io/midi/midi_settings_app.h"
#include "midi/device_settings.h"
#include "midi/protocol/expression_config.h"
#include "midi/protocol/mpe_zones.h"
#include "model/project_bridge/midi_command.h"
#include "project/device_settings.h"
#include "project/midi_device_ref.h"
#include "project/midi_settings.h"
#include "project/midi_settings_store.h"
#include "project/param_address.h"

#include <algorithm>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace deluge::test::midi_settings {

/// @brief The store held for a scope: put back and projected when it ends.
class Held {
public:
	Held() = default;
	~Held() {
		deluge::midi::settings::store() = std::move(saved_);
		deluge::midi::settings::apply();
	}
	Held(const Held&) = delete;
	Held& operator=(const Held&) = delete;
	Held(Held&&) = delete;
	Held& operator=(Held&&) = delete;

private:
	project::MidiSettings saved_ = deluge::midi::settings::store();
};

/// @brief Every learned command gone from the store and the engine's slots, nothing saved.
inline void clear_commands() {
	deluge::midi::settings::capture(); // the engine's follow and device settings, kept through the projection
	project::unlearn_all_commands(deluge::midi::settings::store());
	deluge::midi::settings::apply();
}

/// @brief A command learned as MIDI learn learns it: the engine slot written, then the store told.
/// @param command The command.
/// @param cable The device it was learned from; nullptr for none.
/// @param channel_or_zone The slot's legacy channel-or-zone (a CC adds 18, a program change 36).
/// @param number The note or CC.
/// @param any_port Whether it answers every port of @p cable's endpoint.
inline void learn_command(project::GlobalCommand command, deluge::midi::Device* cable, uint8_t channel_or_zone,
                          uint8_t number, bool any_port = false) {
	::LearnedMIDI& slot = midiEngine.globalMIDICommands[std::to_underlying(command)];
	slot.cable = cable;
	slot.any_port = any_port;
	slot.channelOrZone = channel_or_zone;
	slot.noteOrCC = number;
	deluge::midi::settings::slot_changed(command);
}

/// @brief As if a save had just run: the store caught up with the engine, and no device file left to write.
inline void saved_now() {
	deluge::midi::settings::capture();
	for (project::DeviceFile& file : deluge::midi::settings::store().devices) {
		file.dirty = false;
	}
}

/// @brief Sets @p device's store file to the device as the engine holds it, but with @p lower_members lower-zone member
///        channels on @p direction's side (a file is made if it has none). Nothing reaches the engine until
///        `deluge::midi::settings::apply()`.
inline void store_lower_members(deluge::midi::Device& device, deluge::midi::Direction direction,
                                uint8_t lower_members) {
	const std::optional<project::MidiDeviceRef> ref = deluge::bridge::reference_of(device, false);
	if (!ref.has_value()) {
		return;
	}
	const auto counts = [&](deluge::midi::Direction d) {
		const deluge::midi::MpeZones& zones = device.expression_config().zones(d);
		return project::MidiZoneCounts{.lower_members =
		                                   d == direction ? lower_members : zones.members(deluge::midi::Zone::Lower),
		                               .upper_members = zones.members(deluge::midi::Zone::Upper)};
	};
	const deluge::midi::DeviceSettings& s = device.settings();
	project::set_device(
	    deluge::midi::settings::store(), *ref,
	    project::MidiConnection{.send_clock = s.send_clock,
	                            .receive_clock = s.receive_clock,
	                            .thru = s.thru,
	                            .relative = s.relative,
	                            .velocity_to_level = s.velocity_to_level},
	    project::MidiZones{.in = counts(deluge::midi::Direction::In), .out = counts(deluge::midi::Direction::Out)});
}

/// @brief Whether the next save writes @p device's file: the engine holds settings for it the store has not saved.
/// @param device The device.
/// @return True when its file would be written.
inline bool next_save_writes(deluge::midi::Device& device) {
	const std::optional<project::MidiDeviceRef> ref = deluge::bridge::reference_of(device, false);
	if (!ref.has_value()) {
		return false;
	}
	deluge::midi::settings::capture();
	const std::vector<project::DeviceFile>& devices = deluge::midi::settings::store().devices;
	const auto file =
	    std::ranges::find_if(devices, [&](const project::DeviceFile& f) { return f.settings.device == *ref; });
	return file != devices.end() && file->dirty;
}

/// @brief The map the follow CCs below go in, at the top of the default stack.
inline constexpr std::string_view kFollowMap = "Spec follow";

/// @brief The spec's follow map, put at the top of the default stack, after the engine's settings are captured.
inline project::MidiMappings& follow_map() {
	deluge::midi::settings::capture(); // the engine's follow and device settings, kept through the projection
	project::MidiSettings& store = deluge::midi::settings::store();
	std::vector<std::string>& stack = store.follow.mappings;
	if (std::ranges::find(stack, kFollowMap) == stack.end()) {
		stack.emplace_back(kFollowMap);
	}
	return project::mappings_file(store, kFollowMap).mappings;
}

/// @brief No CC followed: the spec's map owns every param the factory map follows, on no control.
inline void follow_nothing() {
	project::MidiMappings& map = follow_map();
	map.bindings.clear();
	for (const project::MidiBinding& binding : factoryFollowMappings().bindings) {
		map.bindings.push_back(project::MidiBinding{.control = std::nullopt, .target = binding.target, .extras = {}});
	}
	deluge::midi::settings::apply();
}

/// @brief Follow CC @p cc moves @p param, above every other map's binding for it.
/// @param cc The CC.
/// @param param The param it moves.
/// @param scope Whether @p param is a sound's or the song's.
inline void follow_cc(uint8_t cc, project::ParamTarget param, project::ParamScope scope = project::ParamScope::Sound) {
	follow_map().bindings.push_back(project::MidiBinding{
	    .control =
	        project::MidiControl{
	            .type = project::MidiControlType::Cc, .channel = project::kFollowChannel, .number = cc, .extras = {}},
	    .target = project::ParamBindingTarget{.param = param, .scope = scope},
	    .extras = {}});
	deluge::midi::settings::apply();
}

/// @brief The card's `SETTINGS/MIDI` files gone (its folders kept), as a card that never had them.
inline void clear_card() {
	for (const std::string_view dir : {"SETTINGS/MIDI/Devices", "SETTINGS/MIDI/Mappings", "SETTINGS/MIDI"}) {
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
}

} // namespace deluge::test::midi_settings
