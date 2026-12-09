/*
 * Copyright © 2014-2025 Synthstrom Audible Limited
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

#include "midi/usb_event.h"

#include <utility>

namespace deluge::midi {

namespace {
constexpr uint8_t kCinSongPosition = 0x3;
constexpr uint8_t kCinSystem = 0xF;
// Code index numbers below 0x8 are SysEx / system-common framing rather than a status nibble; the two still decoded
// as standalone messages are the 2- and 3-byte system-common ones, whose kind (as the legacy decoder read it) is
// 0xF0 with the status byte's low nibble.
constexpr uint8_t kCinTwoByteSystemCommon = 0x2;
constexpr uint8_t kCinThreeByteSystemCommon = 0x3;
constexpr uint8_t kFirstVoiceCin = 0x8;
constexpr uint8_t kCinSingleByteSystemCommon = 0x5;
constexpr uint8_t kFirstSystemRealTime = 0xF8;
} // namespace

UsbEventPacket pack_event(Message message, uint8_t cable) {
	const uint8_t kind = std::to_underlying(message.kind);
	uint8_t status = kind;
	uint8_t cin = kCinSystem;
	if (!message.is_system()) {
		status = static_cast<uint8_t>(kind | (message.channel & 0x0F));
		cin = kind >> 4;
	}
	else if (message.kind == Kind::SongPosition) {
		cin = kCinSongPosition;
	}
	return UsbEventPacket{
	    .header = static_cast<uint8_t>((cable << 4) | cin),
	    .status = status,
	    .data1 = message.data1,
	    .data2 = message.data2,
	};
}

std::optional<DecodedEvent> decode_event(UsbEventPacket packet) {
	const uint8_t cin = packet.code_index_number();

	uint8_t type = cin;
	if (cin < kFirstVoiceCin) {
		if (cin == kCinTwoByteSystemCommon || cin == kCinThreeByteSystemCommon) {
			type = kCinSystem;
		}
		else if (cin == kCinSingleByteSystemCommon && packet.status >= kFirstSystemRealTime) {
			// System Real-Time should come with CIN 0xF, but some hosts send it with CIN 0x5 (single-byte system
			// common, or SysEx end): the Windows 11 USB MIDI 2 class driver among them. Taken as real-time, so clock,
			// start and stop are not lost and the byte does not end a SysEx in progress; its data bytes carry nothing
			return DecodedEvent{.cable = packet.cable(), .message = Message::from_status(packet.status, 0, 0)};
		}
		else {
			// SysEx fragment, reserved, or single-byte/misc — not a standalone
			// message for the per-message decoder.
			return std::nullopt;
		}
	}

	// Data bytes must be 7-bit; a set high bit signals a corrupt frame.
	if ((packet.data1 & 0x80) != 0 || (packet.data2 & 0x80) != 0) {
		return std::nullopt;
	}

	// The kind comes from the code index number, as it always has; the channel from the status byte.
	return DecodedEvent{
	    .cable = packet.cable(),
	    .message = Message::from_status(static_cast<uint8_t>((type << 4) | (packet.status & 0x0F)), packet.data1,
	                                    packet.data2),
	};
}

} // namespace deluge::midi
