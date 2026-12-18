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

export module deluge.midi.device:device_settings;
import std.compat;

/// @file
/// @brief A MIDI device's saved settings (L4): plain data, kept by the device and, as the seed for ports made later,
///        by a hosted endpoint.

export namespace deluge::midi {

/// @brief A device's settings: plain, saved.
struct DeviceSettings {
	bool send_clock = true;
	bool receive_clock = true;
	bool relative = false;         ///< Receives relative CCs (MIDI takeover).
	bool thru = false;             ///< Its input is sent on to the outputs.
	int32_t velocity_to_level = 0; ///< 0 means none set.
	constexpr bool operator==(const DeviceSettings&) const = default;
};

} // namespace deluge::midi
