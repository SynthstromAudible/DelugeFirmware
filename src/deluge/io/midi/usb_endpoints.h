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
#include <cstddef>
#include <cstdint>

static_assert(MAX_NUM_USB_MIDI_DEVICES == DELUGE_USB_HOST_MIDI_SLOTS, "the app follows every slot the board keeps");

namespace deluge::midi {

/// The USB-MIDI ports' connections, connected and disconnected as the board reports them: the computer the Deluge is
/// plugged into, and each hosted slot's device.
///
/// The board reports what is on each port as level state (deluge_midi_endpoint): a generation, new for each
/// connection. The MIDI routine compares each port with what it last connected there, and disconnects, connects or
/// replaces what changed, so a connection that went and another that came between two routines (a computer replugged,
/// a device swapped) is still seen as a change.
class UsbEndpoints {
public:
	/// Compare each USB port with the board and connect, disconnect or replace what changed. Runs on the MIDI routine,
	/// before its reads.
	void poll();

	/// Whether the app has a computer connected.
	[[nodiscard]] bool computer_connected() const;

private:
	/// Ports the app follows: DIN, the computer and the hosted slots.
	static constexpr std::size_t kPorts = 2 + MAX_NUM_USB_MIDI_DEVICES;

	/// Connect @p endpoint, what the board reports on @p port. False when it could not be (out of RAM), so the next
	/// poll tries again.
	static bool connect_port(DelugeMidiPort port, const DelugeMidiEndpoint& endpoint);
	/// Disconnect whatever is connected on @p port.
	static void disconnect_port(DelugeMidiPort port);

	/// Connect @p endpoint, the device the board reports in @p slot. False when it could not be (out of RAM), so the
	/// next poll tries again; a device with no cables is not connected, and true.
	static bool connect(uint8_t slot, const DelugeMidiEndpoint& endpoint);
	/// Disconnect whatever is connected in @p slot.
	static void disconnect(uint8_t slot);

	std::array<uint32_t, kPorts> seen_{}; ///< each port's generation last connected (0: none)
};

/// The app's hosted slots.
UsbEndpoints& usb_endpoints();

} // namespace deluge::midi
