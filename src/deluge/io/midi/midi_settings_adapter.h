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

#pragma once
/// @file
/// @brief MIDI settings stage 2 only: today's engine fields (the global command slots, MIDI follow's CC tables) as the
///        MIDI settings model, for the resolver. Stage 3 reads the model from SETTINGS/MIDI and deletes this.

#include "project/midi_resolver.h"
#include "project/midi_settings.h"

#include <cstdint>
#include <span>
#include <string>
#include <vector>

class LearnedMIDI;
class MidiFollow;
namespace deluge::midi {
class Device;
} // namespace deluge::midi

/// @brief A device the adapted settings give a stack: a command slot's cable, and whether it hears any of its ports.
struct AdaptedDevice {
	deluge::midi::Device* cable{nullptr};
	bool any_port{false};
	bool operator==(const AdaptedDevice&) const = default;
};

/// @brief A CC today's follow tables give a param beyond its first: the model binds a target to one control, the
///        tables can name one param on several CCs, and stage 2 changes nothing.
struct ExtraFollowCc {
	deluge::project::ParamBindingTarget target;
	uint8_t cc{0};
};

/// @brief Today's settings as the model.
struct AdaptedSettings {
	std::vector<deluge::project::NamedMappings> library; ///< "Commands", "Commands <n>", "Follow"
	std::vector<AdaptedDevice> devices;                  ///< in the order their slots first name them
	std::vector<std::vector<std::string>> device_stacks; ///< each device's stack: its "Commands <n>"
	std::vector<std::string> default_stack;              ///< "Commands", then "Follow"
	std::vector<ExtraFollowCc> extra_follow_ccs;         ///< the tables' CCs past each param's first
};

/// @brief Today's command slots and follow tables as the model.
/// @param commands The global command slots, by GlobalMIDICommand (a slot past the twelve commands is ignored).
/// @param follow   MIDI follow, for its CC tables.
/// @return A `Commands` map of the slots learned with no device, a `Commands <n>` map per (cable, any port) of the
///         rest, and a `Follow` map binding each CC's param on the follow channel and unbinding every factory param the
///         tables no longer name. A slot with no channel, or no note when its command needs one, binds nothing: it
///         answers no message today.
[[nodiscard]] AdaptedSettings adaptEngineSettings(std::span<const LearnedMIDI> commands, const MidiFollow& follow);
