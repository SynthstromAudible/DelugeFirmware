/*
 * Copyright (c) 2023 Aria Burrell (litui)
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

#include "io/midi/device_specific/midi_device_lumi_keys.h" // IWYU pragma: export — the device-specific devices' one include
import std.compat;
import deluge.midi.device;

enum class SpecificMidiDeviceType { NONE = 0, LUMI_KEYS = 1 };

SpecificMidiDeviceType getSpecificMidiDeviceType(uint16_t vendorId, uint16_t productId);

/// @brief The moments a specific hosted device is told of. Add an entry here, and a case to `callSpecificDeviceHook`,
///        for each new one.
enum class SpecificDeviceHook {
	HOOK_ON_CONNECTED = 0,      ///< Once for each freshly connected hosted device.
	HOOK_ON_CHANGE_ROOT_NOTE,   ///< Something changes the root note.
	HOOK_ON_CHANGE_SCALE,       ///< Something changes the scale or mode.
	HOOK_ON_ENTER_SCALE_MODE,   ///< A clip enters scale mode.
	HOOK_ON_EXIT_SCALE_MODE,    ///< A clip leaves scale mode.
	HOOK_ON_MIDI_LEARN,         ///< A MIDI device is learned or unlearned to a clip.
	HOOK_ON_RECALCULATE_COLOUR, ///< Colour is recalculated in clip mode.
	HOOK_ON_TRANSITION_TO_ARRANGER_VIEW,
	HOOK_ON_TRANSITION_TO_CLIP_VIEW,
	HOOK_ON_TRANSITION_TO_SESSION_VIEW,
	HOOK_ON_WRITE_HOSTED_DEVICE_TO_FILE ///< A hosted device's entry is saved (usually after changing settings).
};

/// @brief What a hook that never recolours is given for `colours_follow_clip`.
inline constexpr bool kColoursUnasked = false;

/// @brief Tells @p device of @p hook, if it is a device with hooks (by its USB ids).
/// @param colours_follow_clip Whether the controller's colours follow the current clip right now: the UI's answer at
/// the
///        moment the hook fires, which only the hooks that recolour read (`kColoursUnasked` for the others).
void callSpecificDeviceHook(deluge::midi::Device& device, SpecificDeviceHook hook, bool colours_follow_clip);

/// @brief Tells every listed hosted device of @p hook.
/// @param colours_follow_clip As for callSpecificDeviceHook.
void iterateAndCallSpecificDeviceHook(SpecificDeviceHook hook, bool colours_follow_clip);

/// @brief The UI's answer to whether the controllers' colours follow the current clip, for the firers that run outside
///        the UI (a device connecting, the device table saved).
using ColoursFollowClipFn = bool (*)();

/// @brief Installs the UI's answer; without one no UI mode can be held, so the colours follow the clip.
void setColoursFollowClip(ColoursFollowClipFn answer);

/// @return The installed answer now.
[[nodiscard]] bool coloursFollowClipNow();
