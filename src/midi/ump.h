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

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <utility>

/// @file
/// @brief Universal MIDI Packets (UMP) and the MIDI 1.0 messages they carry: system messages (type 0x1) and MIDI 1.0
///        channel voice messages (type 0x2). The packet layout is the UMP specification's, bit for bit.
namespace deluge::midi {

/// @brief A packet's message type, the top four bits of its first word. A reserved type has no enumerator.
enum class UmpType : uint8_t {
	Utility = 0x0,
	System = 0x1,
	Midi1ChannelVoice = 0x2,
	Data64 = 0x3,
	Midi2ChannelVoice = 0x4,
	Data128 = 0x5,
	FlexData = 0xD,
	Stream = 0xF,
};

/// @brief A Universal MIDI Packet: one to four 32-bit words, the first carrying the type and the group.
struct Ump {
	std::array<uint32_t, 4> words{};

	friend constexpr bool operator==(const Ump&, const Ump&) = default;

	/// @brief The message type, bits 31–28 of the first word.
	[[nodiscard]] constexpr UmpType type() const { return UmpType{static_cast<uint8_t>(words[0] >> 28)}; }

	/// @brief The group, bits 27–24 of the first word.
	[[nodiscard]] constexpr uint8_t group() const { return (words[0] >> 24) & 0x0F; }

	/// @brief How many words the packet takes, by its type.
	[[nodiscard]] constexpr size_t size() const {
		constexpr std::array<uint8_t, 16> kWords{1, 1, 1, 2, 2, 4, 1, 1, 2, 2, 2, 3, 3, 4, 4, 4};
		return kWords[words[0] >> 28];
	}
};

/// @brief The packet a MIDI 1.0 message goes in: type 0x2 for a voice kind, type 0x1 for a system kind.
///
/// The channel and the data bytes are masked to their widths, and data bytes the status does not take are written as
/// 0, so every packet conforms to the specification.
/// @param message The message.
/// @param group The group, masked to four bits.
/// @return The packet; none for a SysEx start or end (SysEx goes in type 0x3 packets) or an undefined system byte.
[[nodiscard]] constexpr std::optional<Ump> to_ump(const Message& message, uint8_t group) {
	switch (message.kind) {
	case Kind::SysExStart:
	case Kind::SysExEnd:
	case Kind::UndefinedF4:
	case Kind::UndefinedF5:
	case Kind::UndefinedF9:
	case Kind::UndefinedFD:
		return std::nullopt;
	default:
		break;
	}
	const UmpType type = message.is_system() ? UmpType::System : UmpType::Midi1ChannelVoice;
	const uint8_t status = message.is_system()
	                           ? std::to_underlying(message.kind)
	                           : static_cast<uint8_t>(std::to_underlying(message.kind) | (message.channel & 0x0F));
	const size_t bytes = bytes_per_status(status);
	const uint32_t data1 = bytes >= 2 ? message.data1 & 0x7F : 0;
	const uint32_t data2 = bytes >= 3 ? message.data2 & 0x7F : 0;
	return Ump{.words = {(uint32_t{std::to_underlying(type)} << 28) | (uint32_t{group & 0x0Fu} << 24)
	                     | (uint32_t{status} << 16) | (data1 << 8) | data2}};
}

/// @brief The MIDI 1.0 message a packet carries. Its group is read apart, with `Ump::group()`.
/// @param ump The packet.
/// @return The message of a type 0x2 packet with a voice status, or of a type 0x1 packet with a defined system
///         status other than SysEx, its unused data bytes 0; none for anything else, or for a data byte with the high
///         bit set.
[[nodiscard]] constexpr std::optional<Message> from_ump(const Ump& ump) {
	const auto status = static_cast<uint8_t>(ump.words[0] >> 16);
	const auto data1 = static_cast<uint8_t>(ump.words[0] >> 8);
	const auto data2 = static_cast<uint8_t>(ump.words[0]);
	if (((data1 | data2) & 0x80) != 0) {
		return std::nullopt; // data bytes are 7-bit: a set high bit is a corrupt packet
	}
	// The data bytes the status does not take are read as 0, so a message round-trips through its packet
	const auto message = [&] {
		const size_t bytes = bytes_per_status(status);
		return Message::from_status(status, bytes >= 2 ? data1 : uint8_t{0}, bytes >= 3 ? data2 : uint8_t{0});
	};
	switch (ump.type()) {
	case UmpType::Midi1ChannelVoice:
		if (status < 0x80 || status >= 0xF0) {
			return std::nullopt;
		}
		return message();
	case UmpType::System:
		switch (status) {
		case 0xF1:
		case 0xF2:
		case 0xF3:
		case 0xF6:
		case 0xF8:
		case 0xFA:
		case 0xFB:
		case 0xFC:
		case 0xFE:
		case 0xFF:
			return message();
		default:
			return std::nullopt;
		}
	default:
		return std::nullopt;
	}
}

} // namespace deluge::midi
