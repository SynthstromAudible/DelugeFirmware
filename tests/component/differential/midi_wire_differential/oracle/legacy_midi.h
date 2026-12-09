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
/// @brief The parts of src/midi the legacy paths call, frozen with them at next e5b75d33d (midi/message.h's
///        bytes_per_status and Message status helpers, midi/usb_event.h's pack_event), so the oracle cannot drift
///        when phase 3 changes those headers. A migration gate: retired with the differential.

#include <cstddef>
#include <cstdint>

namespace legacy_midi {

/// @brief How many bytes a message takes on the wire, its status byte included.
constexpr size_t bytes_per_status(uint8_t status) {
	switch (status) {
	case 0xF0:
	case 0xF4:
	case 0xF5:
	case 0xF6:
	case 0xF7:
	case 0xF8:
	case 0xF9:
	case 0xFA:
	case 0xFB:
	case 0xFC:
	case 0xFD:
	case 0xFE:
	case 0xFF:
		return 1;
	case 0xF1:
	case 0xF3:
		return 2;
	default:
		return (status >> 4 == 0x0C || status >> 4 == 0x0D) ? 2 : 3;
	}
}

/// @brief A MIDI 1.0 message: its kind (the status with the channel bits clear, or the system status), its channel
///        and its two data bytes, kept as given.
struct Message {
	uint8_t kind;
	uint8_t channel;
	uint8_t data1;
	uint8_t data2;

	[[nodiscard]] constexpr bool is_system() const { return kind >= 0xF0; }

	[[nodiscard]] constexpr uint8_t status_byte() const {
		return is_system() ? kind : static_cast<uint8_t>(kind | channel);
	}

	[[nodiscard]] static constexpr Message from_status(uint8_t status, uint8_t data1, uint8_t data2) {
		if (status >= 0xF0) {
			return Message{.kind = status, .channel = 0, .data1 = data1, .data2 = data2};
		}
		return Message{.kind = static_cast<uint8_t>(status & 0xF0),
		               .channel = static_cast<uint8_t>(status & 0x0F),
		               .data1 = data1,
		               .data2 = data2};
	}
};

/// @brief A USB-MIDI 1.0 event packet.
struct UsbEventPacket {
	uint8_t header;
	uint8_t status;
	uint8_t data1;
	uint8_t data2;
};

/// @brief pack_event: the code index follows the status; song position takes 0x3, every other system message 0xF.
constexpr UsbEventPacket pack_event(Message message, uint8_t cable = 0) {
	uint8_t status = message.kind;
	uint8_t cin = 0xF;
	if (!message.is_system()) {
		status = static_cast<uint8_t>(message.kind | (message.channel & 0x0F));
		cin = message.kind >> 4;
	}
	else if (message.kind == 0xF2) {
		cin = 0x3;
	}
	return UsbEventPacket{
	    .header = static_cast<uint8_t>((cable << 4) | cin),
	    .status = status,
	    .data1 = message.data1,
	    .data2 = message.data2,
	};
}

} // namespace legacy_midi
