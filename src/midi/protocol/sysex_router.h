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
#include <optional>
#include <span>
#include <variant>

namespace deluge::midi {

/// @brief The Deluge's registered manufacturer ID with its device byte: `00 21 7B` is Synthstrom Audible, `01` the
/// Deluge.
inline constexpr std::array<uint8_t, 4> kDelugeSysexId{0x00, 0x21, 0x7B, 0x01};

/// @brief The non-commercial manufacturer ID the Deluge's tools used before it had its own. Deprecated: still accepted
/// and answered in kind, to be dropped once the tools send `kDelugeSysexId`.
inline constexpr uint8_t kDeveloperSysexId = 0x7D;

/// @brief Which manufacturer ID a Deluge command arrived under.
enum class SysexId : uint8_t { Deluge, Developer };

/// @brief A universal non-real-time identity request addressed to any device (`F0 7E 7F 06 01 … F7`).
struct IdentityRequest {
	friend constexpr bool operator==(IdentityRequest, IdentityRequest) = default;
};

/// @brief A command addressed to the Deluge: the ID it arrived under, its command byte, and its payload from the
/// command byte through the closing F7.
struct DelugeCommand {
	SysexId id;
	uint8_t command;
	std::span<const uint8_t> payload;
};

/// @brief A SysEx message the Deluge answers or acts on.
using SysexRequest = std::variant<IdentityRequest, DelugeCommand>;

namespace sysex_detail {

inline constexpr uint8_t kStart = 0xF0;
inline constexpr uint8_t kEnd = 0xF7;
inline constexpr uint8_t kUniversalNonRealTime = 0x7E;
inline constexpr uint8_t kAnyDevice = 0x7F;
inline constexpr uint8_t kGeneralInformation = 0x06;
inline constexpr uint8_t kIdentityRequest = 0x01;
inline constexpr uint8_t kIdentityReply = 0x02;
inline constexpr uint8_t kPong = 0x7F;

/// The shortest message any request is read from: the start byte, an ID byte and two more.
inline constexpr std::size_t kShortestRequest = 4;

} // namespace sysex_detail

/// @brief The request @p message carries, or nothing for a message the Deluge neither answers nor acts on: another
/// manufacturer's, a universal message other than an identity request to any device, or one too short for its form.
/// Never reads past @p message.
[[nodiscard]] constexpr std::optional<SysexRequest> route_sysex(std::span<const uint8_t> message) {
	using namespace sysex_detail;
	if (message.size() < kShortestRequest) {
		return std::nullopt;
	}
	if (message[1] == kUniversalNonRealTime && message[2] == kAnyDevice) {
		if (message.size() > 4 && message[3] == kGeneralInformation && message[4] == kIdentityRequest) {
			return IdentityRequest{};
		}
		return std::nullopt;
	}
	const auto command = [&](SysexId id, std::size_t offset) -> std::optional<SysexRequest> {
		if (message.size() <= offset) {
			return std::nullopt;
		}
		return DelugeCommand{.id = id, .command = message[offset], .payload = message.subspan(offset)};
	};
	const std::size_t deluge_offset = 1 + kDelugeSysexId.size();
	if (message.size() >= deluge_offset
	    && std::ranges::equal(message.subspan(1, kDelugeSysexId.size()), kDelugeSysexId)) {
		return command(SysexId::Deluge, deluge_offset);
	}
	if (message[1] == kDeveloperSysexId) {
		return command(SysexId::Developer, 2);
	}
	return std::nullopt;
}

/// @brief The universal identity reply: the Deluge's ID as manufacturer and family, member 0, and the firmware version
/// @p major. @p minor. @p patch as the first three of its four version bytes.
[[nodiscard]] constexpr std::array<uint8_t, 17> identity_reply(uint8_t major, uint8_t minor, uint8_t patch) {
	using namespace sysex_detail;
	return {kStart,
	        kUniversalNonRealTime,
	        kAnyDevice,
	        kGeneralInformation,
	        kIdentityReply,
	        kDelugeSysexId[0],
	        kDelugeSysexId[1],
	        kDelugeSysexId[2],
	        kDelugeSysexId[3], // device family, 14 bits LSB first
	        0,
	        0, // device family member, 14 bits LSB first
	        0,
	        major,
	        minor,
	        patch,
	        0,
	        kEnd};
}

/// @brief The pong answering @p ping, under the Deluge ID (a cable answering under the developer ID rewrites it with
/// `reply_header`). It echoes the data byte after the ping's command, or 0 when the command has none before its F7.
[[nodiscard]] constexpr std::array<uint8_t, 8> ping_reply(const DelugeCommand& ping) {
	using namespace sysex_detail;
	constexpr uint8_t kDataMask = 0x80;
	const uint8_t echo = ping.payload.size() >= 2 && (ping.payload[1] & kDataMask) == 0 ? ping.payload[1] : 0;
	return {kStart, kDelugeSysexId[0], kDelugeSysexId[1], kDelugeSysexId[2], kDelugeSysexId[3], kPong, echo, kEnd};
}

/// @brief A SysEx message to send as two parts, back to back.
struct SysexParts {
	std::span<const uint8_t> head;
	std::span<const uint8_t> tail;
};

/// @brief @p message as a cable sends it when its requests use @p id: under the developer ID, a message that starts
/// with the Deluge header (`F0 00 21 7B 01`) goes as `F0 7D` and the rest after the header; anything else, the
/// identity reply and other manufacturers' messages included, goes as it is.
[[nodiscard]] constexpr SysexParts reply_header(SysexId id, std::span<const uint8_t> message) {
	using namespace sysex_detail;
	static constexpr std::array<uint8_t, 2> kDeveloperHead{kStart, kDeveloperSysexId};
	const std::size_t header = 1 + kDelugeSysexId.size();
	if (id == SysexId::Developer && message.size() >= header && message[0] == kStart
	    && std::ranges::equal(message.subspan(1, kDelugeSysexId.size()), kDelugeSysexId)) {
		return {.head = kDeveloperHead, .tail = message.subspan(header)};
	}
	return {.head = message, .tail = {}};
}

} // namespace deluge::midi
