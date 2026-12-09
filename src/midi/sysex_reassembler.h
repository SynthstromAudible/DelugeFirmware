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

#include "midi/ump.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <utility>

/// @file
/// @brief Whole SysEx messages rebuilt from UMP SysEx7 packets (type 0x3), one rule for every transport.
namespace deluge::midi {

/// @brief Rebuilds SysEx messages from the type-0x3 packets of one cable, in a fixed buffer.
///
/// A Start or Complete packet begins a message, discarding an unfinished one; Continue and End append to it; End or
/// Complete delivers it, framed by `F0` and `F7`. A Continue or End with no message open is dropped. A message that
/// outgrows the buffer is dropped, with every packet up to the next Start or Complete. A packet of another type, or
/// whose byte count is above six, is dropped and changes nothing.
class SysexReassembler {
public:
	/// @brief The largest message delivered, `F0` and `F7` included.
	static constexpr size_t kCapacity = 1024;

	/// @brief Feeds one packet.
	/// @return The whole message, framed by `F0` and `F7`, when this packet finishes one; valid until the next push or
	///         reset.
	[[nodiscard]] std::optional<std::span<uint8_t>> push(const Ump& packet);

	/// @brief Forgets any message in progress.
	void reset() {
		state_ = State::Idle;
		size_ = 0;
	}

private:
	/// An overflowing message closes the reassembler like a finished one: what follows, up to the next Start or
	/// Complete, has nothing open to join.
	enum class State : uint8_t { Idle, Open };
	enum class Status : uint8_t { Complete = 0, Start = 1, Continue = 2, End = 3 };

	static constexpr size_t kMaxChunkBytes = 6;

	std::array<uint8_t, kCapacity> buffer_{};
	size_t size_ = 0;
	State state_ = State::Idle;
};

inline std::optional<std::span<uint8_t>> SysexReassembler::push(const Ump& packet) {
	const auto status = static_cast<Status>((packet.words[0] >> 20) & 0x0F);
	const size_t count = (packet.words[0] >> 16) & 0x0F;
	if (packet.type() != UmpType::Data64 || count > kMaxChunkBytes || std::to_underlying(status) > 3) {
		return std::nullopt;
	}
	const bool begins = status == Status::Complete || status == Status::Start;
	const bool ends = status == Status::Complete || status == Status::End;

	if (begins) {
		state_ = State::Open;
		size_ = 0;
		buffer_[size_++] = 0xF0;
	}
	if (state_ != State::Open) {
		return std::nullopt;
	}

	const std::array<uint8_t, kMaxChunkBytes> bytes{
	    static_cast<uint8_t>(packet.words[0] >> 8),  static_cast<uint8_t>(packet.words[0]),
	    static_cast<uint8_t>(packet.words[1] >> 24), static_cast<uint8_t>(packet.words[1] >> 16),
	    static_cast<uint8_t>(packet.words[1] >> 8),  static_cast<uint8_t>(packet.words[1]),
	};
	for (size_t i = 0; i < count; i++) {
		// The last place is kept for the closing F7.
		if (size_ == kCapacity - 1) {
			state_ = State::Idle;
			return std::nullopt;
		}
		buffer_[size_++] = bytes[i];
	}

	if (!ends) {
		return std::nullopt;
	}
	buffer_[size_++] = 0xF7;
	state_ = State::Idle;
	return std::span<uint8_t>{buffer_.data(), size_};
}

} // namespace deluge::midi
