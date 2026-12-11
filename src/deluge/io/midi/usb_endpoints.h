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

#include "board_config.h" // MAX_NUM_USB_MIDI_DEVICES
#include "libdeluge/midi_io.h"
#include <array>
#include <cstdint>

namespace deluge::midi {

/// Hosted USB-MIDI slots, connected and disconnected as the board reports them.
///
/// The board reports each slot's device as level state (deluge_midi_usb_host_endpoint): a generation, new for each
/// device plugged in. The app's routine compares each slot with what it last connected there, and disconnects,
/// connects or replaces what changed, so a device unplugged and another plugged in between two routines is still
/// seen as a change.
class UsbEndpoints {
public:
	/// Compare each slot with the board and connect, disconnect or replace what changed. Runs on the app loop.
	void poll();

private:
	/// Connect @p endpoint, the device the board reports in @p slot. False when it could not be (out of RAM), so the
	/// next poll tries again; a device with no cables is not connected, and true.
	static bool connect(uint8_t slot, const DelugeMidiEndpoint& endpoint);
	/// Disconnect whatever is connected in @p slot.
	static void disconnect(uint8_t slot);

	std::array<uint32_t, MAX_NUM_USB_MIDI_DEVICES> seen_{}; ///< each slot's generation last connected (0: none)
};

/// The app's hosted slots.
UsbEndpoints& usb_endpoints();

} // namespace deluge::midi
