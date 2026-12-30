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

import std.compat;

namespace deluge::project {

/// @brief What a CV output channel carries. Saved as the integer `cv2Source` attribute.
enum class CVMode : uint8_t {
	OFF,
	PITCH,      ///< note pitch, volts per octave
	MOD,        ///< the mod wheel / Y expression
	AFTERTOUCH, ///< channel or polyphonic pressure
	VELOCITY,   ///< note-on velocity
};

/// @brief What a CV track's gate output sends.
enum class CvGate : uint8_t {
	Off,
	Gate,    ///< high while a note is held
	Trigger, ///< a pulse at each note's start
};

/// @brief What a CV track's two CV outputs and two gates play.
struct CvPlayModes {
	std::array<CVMode, 2> cv{CVMode::OFF, CVMode::OFF};
	std::array<CvGate, 2> gate{CvGate::Off, CvGate::Off};
	bool operator==(const CvPlayModes&) const = default;
};

/// @brief What a CV track on @p channel plays before its second CV's source is chosen: on one, gate 1 and CV 1's
///        pitch; on two, gate 2 and CV 2's pitch; on both, gate 1 with gate 2 as its trigger, CV 1's pitch and CV 2's
///        aftertouch. A channel past both plays as one.
/// @param channel The track's channel: 0 one, 1 two, 2 both.
[[nodiscard]] CvPlayModes cv_channel_modes(int32_t channel) noexcept;

/// @brief What a CV track on @p channel plays with its second CV's source @p cv2_source: its channel's modes
///        (cv_channel_modes), the second CV carrying @p cv2_source.
[[nodiscard]] CvPlayModes cv_play_modes(int32_t channel, CVMode cv2_source) noexcept;

} // namespace deluge::project
