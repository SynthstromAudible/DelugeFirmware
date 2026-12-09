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

// The legacy send paths, frozen at next e5b75d33d (see legacy.h). A migration gate: retire with the differential once
// MIDI library phase 3 has shipped in a release.

#include "legacy.h"

#include "midi/message.h"
#include "midi/usb_event.h"

#include <cstdint>

using deluge::midi::Message;

namespace {

/// @brief A packet's wire bytes as a big-endian word.
uint32_t word_of(uint8_t header, uint8_t status, uint8_t data1, uint8_t data2) {
	return (uint32_t{header} << 24) | (uint32_t{status} << 16) | (uint32_t{data1} << 8) | data2;
}

} // namespace

extern "C" {

uint32_t legacy_din_send(uint8_t status_byte, uint8_t data1, uint8_t data2, uint8_t* bytes) {
	// MidiEngine::sendSerialMidi
	const Message message = Message::from_status(status_byte, data1, data2);
	const uint8_t statusByte = message.status_byte();
	const auto messageLength = static_cast<int32_t>(deluge::midi::bytes_per_status(statusByte));

	bytes[0] = statusByte;
	if (messageLength >= 2) {
		bytes[1] = message.data1;
		if (messageLength == 3) {
			bytes[2] = message.data2;
		}
	}
	return static_cast<uint32_t>(messageLength);
}

uint32_t legacy_sysex_usb_pack(const uint8_t* data, uint32_t length, uint8_t portNumber, uint32_t* out) {
	// MIDICableUSB::sendSysex's packing loop
	const auto len = static_cast<int32_t>(length);
	uint32_t sent = 0;
	int32_t pos = 0;
	while (pos < len) {
		int32_t status, byte0 = 0, byte1 = 0, byte2 = 0;
		byte0 = data[pos];
		if (len - pos > 3) {
			status = 0x4; // sysex start or continue
			byte1 = data[pos + 1];
			byte2 = data[pos + 2];
			pos += 3;
		}
		else {
			status = 0x4 + (len - pos); // sysex end with N bytes
			if ((len - pos) > 1) {
				byte1 = data[pos + 1];
			}
			if ((len - pos) > 2) {
				byte2 = data[pos + 2];
			}
			pos = len;
		}
		status |= (portNumber << 4);
		out[sent++] = word_of(static_cast<uint8_t>(status), static_cast<uint8_t>(byte0), static_cast<uint8_t>(byte1),
		                      static_cast<uint8_t>(byte2));
	}
	return sent;
}

uint32_t legacy_pack_event(uint8_t status, uint8_t data1, uint8_t data2, uint8_t cable) {
	const deluge::midi::UsbEventPacket packet =
	    deluge::midi::pack_event(Message::from_status(status, data1, data2), cable);
	return word_of(packet.header, packet.status, packet.data1, packet.data2);
}

} // extern "C"
