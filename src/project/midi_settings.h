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
/// @brief The MIDI settings the card keeps under SETTINGS/MIDI: a device's settings (Devices/<label>.json), a mappings
///        file's bindings (Mappings/<name>.json) and MIDI follow's settings (Follow.json).

#include "project/device_settings.h"
#include "project/midi_device_ref.h"
#include "project/param_address.h"
#include "serialization/schema/extras.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <variant>
#include <vector>

namespace deluge::project {

/// @brief How many member channels each MPE zone has, as MIDIDevices.XML saves them (no bend ranges).
struct MidiZoneCounts {
	uint8_t lower_members{0};             ///< 0 to 15
	uint8_t upper_members{0};             ///< 0 to 15
	serialization::schema::Extras extras; ///< keys a newer firmware wrote, kept and written back
	bool operator==(const MidiZoneCounts&) const = default;
};

/// @brief A device's MPE zones, what it sends and what it is sent.
struct MidiZones {
	MidiZoneCounts in;
	MidiZoneCounts out;
	serialization::schema::Extras extras; ///< keys a newer firmware wrote, kept and written back
	bool operator==(const MidiZones&) const = default;
};

/// @brief How the Deluge talks to a device: clock each way, thru, relative CCs and velocity's pull on level. Defaults
///        as a device the Deluge has never seen.
struct MidiConnection {
	bool send_clock{true};
	bool receive_clock{true};
	bool thru{false};
	bool relative{false};
	int32_t velocity_to_level{0};
	serialization::schema::Extras extras; ///< keys a newer firmware wrote, kept and written back
	bool operator==(const MidiConnection&) const = default;
};

/// @brief One device's settings: which device, how it is talked to, its zones and its mappings stack (bottom first).
struct MidiDeviceSettings {
	MidiDeviceRef device;
	MidiConnection connection;
	MidiZones zones;
	std::vector<std::string> mappings; ///< names in Mappings/, the last on top
	serialization::schema::Extras extras;
	bool operator==(const MidiDeviceSettings&) const = default;
};

/// @brief What kind of message a control is.
enum class MidiControlType : uint8_t { Note, Cc, ProgramChange };

/// A control's channel meaning the lower MPE zone's master channel.
inline constexpr uint8_t kLowerZoneChannel = 16;
/// A control's channel meaning the upper MPE zone's master channel.
inline constexpr uint8_t kUpperZoneChannel = 17;
/// A control's channel meaning MIDI follow's channel for whatever the target applies to.
inline constexpr uint8_t kFollowChannel = 18;

/// @brief The message a binding listens for.
struct MidiControl {
	MidiControlType type{MidiControlType::Cc};
	uint8_t channel{0};            ///< 0 to 15, or kLowerZoneChannel, kUpperZoneChannel, kFollowChannel
	std::optional<uint8_t> number; ///< the note or CC; none for any (a program change, a whole-channel transpose)
	serialization::schema::Extras extras; ///< keys a newer firmware wrote, kept and written back
	bool operator==(const MidiControl&) const = default;
};

/// @brief Which sound a parameter binding moves: the one under focus, or the song's global one.
enum class ParamScope : uint8_t { Sound, Global };

/// @brief A binding to a parameter.
struct ParamBindingTarget {
	ParamTarget param;
	ParamScope scope{ParamScope::Sound};
	bool operator==(const ParamBindingTarget&) const = default;
};

/// @brief A binding to one of the global commands (play, record, undo, …).
struct CommandBindingTarget {
	GlobalCommand command{GlobalCommand::PLAY};
	bool operator==(const CommandBindingTarget&) const = default;
};

/// @brief What a binding moves.
using BindingTarget = std::variant<ParamBindingTarget, CommandBindingTarget>;

/// @brief A control bound to a target. With no control the binding is unbound: it hides a lower map's binding of
///        the same target.
struct MidiBinding {
	std::optional<MidiControl> control;
	BindingTarget target;
	serialization::schema::Extras extras; ///< keys a newer firmware wrote, kept and written back
	bool operator==(const MidiBinding&) const = default;
};

/// @brief A mappings file: bindings, any of which may share a control.
struct MidiMappings {
	std::vector<MidiBinding> bindings;
	serialization::schema::Extras extras;
	bool operator==(const MidiMappings&) const = default;
};

/// @brief One MIDI follow channel: a channel or zone, heard from one device or from any.
struct FollowChannel {
	uint8_t channel_or_zone{0};           ///< 0 to 15, or kLowerZoneChannel, kUpperZoneChannel
	std::optional<MidiDeviceRef> device;  ///< none for any device
	serialization::schema::Extras extras; ///< keys a newer firmware wrote, kept and written back
	bool operator==(const FollowChannel&) const = default;
};

/// MIDI follow's channels: A, B, C, then Track 1 to 16, in MIDIFollowChannelType order.
inline constexpr std::size_t kNumFollowChannels = 19;

/// @brief Which follow channel feedback goes out on.
enum class FollowFeedbackChannel : uint8_t { None, A, B, C, Track, TrackAndA, TrackAndB, TrackAndC };

/// @brief How often automation is fed back.
enum class FollowFeedbackAutomation : uint8_t { Disabled, Low, Medium, High };

/// @brief What MIDI follow sends back to a controller.
struct FollowFeedback {
	FollowFeedbackChannel channel{FollowFeedbackChannel::None};
	FollowFeedbackAutomation automation{FollowFeedbackAutomation::Disabled};
	bool filter{false};
	serialization::schema::Extras extras; ///< keys a newer firmware wrote, kept and written back
	bool operator==(const FollowFeedback&) const = default;
};

/// @brief MIDI follow's settings and the default mappings stack. Defaults as a Deluge never set up.
struct MidiFollowSettings {
	std::array<std::optional<FollowChannel>, kNumFollowChannels> channels{}; ///< none: not set
	int32_t kit_root_note{36};
	FollowFeedback feedback;
	bool display_param_popup{false};
	std::vector<std::string> mappings; ///< the default stack: names in Mappings/, the last on top
	bool flash_imported{false};        ///< the old flash settings were carried over once
	bool legacy_notice_shown{false};   ///< the old-files notice was shown once
	serialization::schema::Extras extras;
	bool operator==(const MidiFollowSettings&) const = default;
};

} // namespace deluge::project
