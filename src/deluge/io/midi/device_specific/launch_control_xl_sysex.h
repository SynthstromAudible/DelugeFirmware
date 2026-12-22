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

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

/// The SysEx a Novation Launch Control XL (MK1/MK2) understands and answers with, from its Programmer's Reference
/// Guide. The identity reply isn't in the guide: it's what the units send
namespace launch_control_xl {

/// The universal identity request, which the unit answers with its identity reply
constexpr std::array<uint8_t, 6> kIdentityRequest{0xF0, 0x7E, 0x7F, 0x06, 0x01, 0xF7};

/// Whether this is a Launch Control XL's identity reply: F0 7E <device ID> 06 02 00 20 29 61 00 00 00 <version> F7
constexpr bool isIdentityReply(std::span<uint8_t const> sysex) {
	constexpr std::array<uint8_t, 2> kUniversal{0xF0, 0x7E};
	// Identity reply, Novation, then the family and model
	constexpr std::array<uint8_t, 9> kIdentity{0x06, 0x02, 0x00, 0x20, 0x29, 0x61, 0x00, 0x00, 0x00};
	constexpr size_t kIdentityStart = 3; // After the device ID, which can be any
	return sysex.size() > kIdentityStart + kIdentity.size()
	       && std::ranges::equal(sysex.first(kUniversal.size()), kUniversal)
	       && std::ranges::equal(sysex.subspan(kIdentityStart, kIdentity.size()), kIdentity);
}

constexpr size_t kNumColumns = 8;
/// What the two buttons under a column's fader show: the top one's green or dim red for playing or muted, and the
/// bottom one's yellow for soloed
enum class Column : uint8_t { OFF, MUTED, PLAYING, SOLOED };
using Columns = std::array<Column, kNumColumns>;

/// 8 user templates, then 8 factory ones. Each keeps its own LEDs
constexpr uint8_t kNumTemplates = 16;

/// Header and template, an LED index and value for each column's two buttons, then F7
using LEDMessage = std::array<uint8_t, 8 + kNumColumns * 4 + 1>;

/// The message which sets both rows of buttons' LEDs in one template:
/// F0 00 20 29 02 11 78 <template> [<LED index> <value>]... F7
constexpr LEDMessage ledMessage(Columns const& columns, uint8_t template_index) {
	// An LED's value is 12 + red + 16 * green, each 0-3
	constexpr uint8_t kLedOff = 12;
	constexpr uint8_t kLedRedLow = 13;
	constexpr uint8_t kLedGreenHigh = 60;
	constexpr uint8_t kLedYellowHigh = 62;
	constexpr uint8_t kFirstTopLed = 24;
	constexpr uint8_t kFirstBottomLed = 32;

	LEDMessage message{0xF0, 0x00, 0x20, 0x29, 0x02, 0x11, 0x78, template_index};
	size_t position = 8;
	for (size_t i = 0; i < kNumColumns; i++) {
		uint8_t top = kLedOff;
		if (columns[i] == Column::PLAYING) {
			top = kLedGreenHigh;
		}
		else if (columns[i] == Column::MUTED) {
			top = kLedRedLow;
		}
		message[position++] = kFirstTopLed + i;
		message[position++] = top;
		message[position++] = kFirstBottomLed + i;
		message[position++] = columns[i] == Column::SOLOED ? kLedYellowHigh : kLedOff;
	}
	message[position] = 0xF7;
	return message;
}

} // namespace launch_control_xl
