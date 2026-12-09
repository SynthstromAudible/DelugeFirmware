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

#include "midi/message.h"
#include "midi/usb_event.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <utility>

/// @file
/// @brief Frozen copies of the MIDI code the typed message replaced, kept as the oracle the new code is compared with:
///        the same bytes on every wire, whatever the rewrite.
namespace legacy_oracle {

/// @brief `bytesPerStatusMessage`, verbatim.
/// @param status A status byte.
/// @return How many bytes its message takes, status included.
constexpr size_t bytes_per_status(uint8_t status) {
	if (status == 0xF0 || status == 0xF4 || status == 0xF5 || status == 0xF6 || status == 0xF7 || status == 0xF8
	    || status == 0xF9 || status == 0xFA || status == 0xFB || status == 0xFC || status == 0xFD || status == 0xFE
	    || status == 0xFF) {
		return 1;
	}
	if (status == 0xF1 || status == 0xF3 || status >> 4 == 0x0C || status >> 4 == 0x0D) {
		return 2;
	}
	return 3;
}

/// @brief `setupUSBMessage`: the USB-MIDI word on cable 0 of a message in the old four fields.
/// @param status_type The status nibble, 0xF for system messages.
/// @param channel The channel, or the system function.
/// @param data1 The first data byte.
/// @param data2 The second data byte.
/// @return The little-endian event word.
constexpr uint32_t usb_word(uint8_t status_type, uint8_t channel, uint8_t data1, uint8_t data2) {
	const uint8_t first_byte = (channel & 15) | (status_type << 4);
	const uint8_t cin = first_byte == 0xF2 ? 0x03 : status_type;
	return (uint32_t{data2} << 24) | (uint32_t{data1} << 16) | (uint32_t{first_byte} << 8) | cin;
}

/// @brief The old `decode_event`, giving `{cable, status_type, channel, data1, data2}`.
/// @param packet A USB-MIDI event packet.
/// @return The decoded fields, or none where the old decoder gave none.
constexpr std::optional<std::array<uint8_t, 5>> decode(deluge::midi::UsbEventPacket packet) {
	const uint8_t cin = packet.header & 0x0F;
	const uint8_t cable = packet.header >> 4;
	uint8_t status_type = cin;
	if (cin < 0x8) {
		if (cin == 0x2 || cin == 0x3) {
			status_type = 0x0F;
		}
		else if (cin == 0x5 && packet.status >= 0xF8) {
			return std::array<uint8_t, 5>{cable, 0x0F, static_cast<uint8_t>(packet.status & 0x0F), 0, 0};
		}
		else {
			return std::nullopt;
		}
	}
	if ((packet.data1 & 0x80) != 0 || (packet.data2 & 0x80) != 0) {
		return std::nullopt;
	}
	return std::array<uint8_t, 5>{cable, status_type, static_cast<uint8_t>(packet.status & 0x0F), packet.data1,
	                              packet.data2};
}

/// @brief A message's old four fields: the status nibble, the channel (the function for system kinds) and the data.
/// @param m The message.
/// @return `{status_type, channel, data1, data2}`.
constexpr std::array<uint8_t, 4> fields(const deluge::midi::Message& m) {
	const auto kind = std::to_underlying(m.kind);
	return {static_cast<uint8_t>(kind >> 4), m.is_system() ? static_cast<uint8_t>(kind & 0x0F) : m.channel, m.data1,
	        m.data2};
}

} // namespace legacy_oracle
