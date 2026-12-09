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

#pragma once

#include "midi/message.h"
#include <cstdint>
#include <optional>
#include <utility>

/// USB-MIDI 1.0 event-packet (de)serialization — pure protocol, no hardware or
/// transport. The USB transport (BSP) moves opaque 4-byte groups; this library
/// turns them into and out of `Message`s. Part of the dependency-free
/// `deluge_midi` library.
namespace deluge::midi {

namespace usb_event_detail {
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
} // namespace usb_event_detail

/// A USB-MIDI 1.0 event packet: the 4-byte group as it sits in a USB bulk
/// buffer. Byte 0 is the *cable number* (high nibble) and *code index number*
/// (low nibble); bytes 1..3 are the MIDI status + data bytes.
struct UsbEventPacket {
	uint8_t header{}; ///< (cable << 4) | code index number
	uint8_t status{}; ///< MIDI status byte: the kind, with the channel for a voice kind
	uint8_t data1{};
	uint8_t data2{};

	[[nodiscard]] constexpr uint8_t cable() const { return header >> 4; }
	[[nodiscard]] constexpr uint8_t code_index_number() const { return header & 0x0F; }

	/// The little-endian 32-bit word as the SPI/DMA engine reads and writes it
	/// (byte 0 is the least-significant byte).
	[[nodiscard]] constexpr uint32_t word() const {
		return uint32_t{header} | (uint32_t{status} << 8) | (uint32_t{data1} << 16) | (uint32_t{data2} << 24);
	}

	[[nodiscard]] static constexpr UsbEventPacket from_word(uint32_t w) {
		return UsbEventPacket{
		    .header = static_cast<uint8_t>(w),
		    .status = static_cast<uint8_t>(w >> 8),
		    .data1 = static_cast<uint8_t>(w >> 16),
		    .data2 = static_cast<uint8_t>(w >> 24),
		};
	}

	friend constexpr bool operator==(UsbEventPacket, UsbEventPacket) = default;
};
static_assert(sizeof(UsbEventPacket) == 4);

/// Pack a channel/system `message` into a USB-MIDI event packet on virtual
/// `cable`. The code index number follows the message's status, with the one
/// special case the spec calls for (a song-position-pointer uses CIN 0x3).
[[nodiscard]] constexpr UsbEventPacket pack_event(Message message, uint8_t cable = 0) {
	const uint8_t kind = std::to_underlying(message.kind);
	uint8_t status = kind;
	uint8_t cin = usb_event_detail::kCinSystem;
	if (!message.is_system()) {
		status = static_cast<uint8_t>(kind | (message.channel & 0x0F));
		cin = kind >> 4;
	}
	else if (message.kind == Kind::SongPosition) {
		cin = usb_event_detail::kCinSongPosition;
	}
	return UsbEventPacket{
	    .header = static_cast<uint8_t>((cable << 4) | cin),
	    .status = status,
	    .data1 = message.data1,
	    .data2 = message.data2,
	};
}

/// A decoded USB-MIDI event: the message and the virtual cable it arrived on.
struct DecodedEvent {
	uint8_t cable;
	Message message;

	friend constexpr bool operator==(DecodedEvent, DecodedEvent) = default;
};

/// Decode a USB-MIDI event packet into a message + cable. Returns `nullopt` for
/// packets a per-message decoder should *not* dispatch directly: SysEx fragments
/// (handled by a streaming parser), reserved/empty code index numbers, and
/// packets whose data bytes have the high bit set (a transmission error).
[[nodiscard]] constexpr std::optional<DecodedEvent> decode_event(UsbEventPacket packet) {
	const uint8_t cin = packet.code_index_number();

	uint8_t type = cin;
	if (cin < usb_event_detail::kFirstVoiceCin) {
		if (cin == usb_event_detail::kCinTwoByteSystemCommon || cin == usb_event_detail::kCinThreeByteSystemCommon) {
			type = usb_event_detail::kCinSystem;
		}
		else if (cin == usb_event_detail::kCinSingleByteSystemCommon
		         && packet.status >= usb_event_detail::kFirstSystemRealTime) {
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
