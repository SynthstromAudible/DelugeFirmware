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

#include <algorithm>
#include <array>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <utility>

/// @file
/// @brief Whole SysEx messages to UMP SysEx7 packets (type 0x3), and a sender that streams them as room allows.
namespace deluge::midi {

/// @brief A whole SysEx message, `F0 … F7`, as type-0x3 packets on one group, one packet at a time.
///
/// Payload bytes are masked to seven bits. Up to six go in one Complete packet; more go in a Start, Continues and an
/// End, six bytes each but the last.
class Sysex7Chunker {
public:
	/// @param sysex The whole message, framed by `F0` and `F7`; it must outlive the chunker.
	/// @param group The group, masked to four bits.
	Sysex7Chunker(std::span<const uint8_t> sysex, uint8_t group)
	    : payload_{sysex.size() >= 2 ? sysex.subspan(1, sysex.size() - 2) : std::span<const uint8_t>{}},
	      group_{static_cast<uint8_t>(group & 0x0F)} {}

	/// @brief The next packet; none once the message is done.
	[[nodiscard]] std::optional<Ump> next() {
		if (done()) {
			return std::nullopt;
		}
		const size_t count = std::min(kChunkBytes, payload_.size() - position_);
		const bool first = position_ == 0;
		const bool last = position_ + count == payload_.size();
		const Status status = status_for(first, last);
		std::array<uint8_t, kChunkBytes> b{};
		// A SysEx7 packet carries 7-bit bytes; one with the top bit set would not conform, and be dropped whole.
		std::transform(payload_.begin() + static_cast<ptrdiff_t>(position_),
		               payload_.begin() + static_cast<ptrdiff_t>(position_ + count), b.begin(),
		               [](uint8_t byte) { return static_cast<uint8_t>(byte & 0x7F); });
		position_ += count;
		started_ = true;
		return Ump{.words = {(0x3u << 28) | (uint32_t{group_} << 24) | (uint32_t{std::to_underlying(status)} << 20)
		                         | (static_cast<uint32_t>(count) << 16) | (uint32_t{b[0]} << 8) | b[1],
		                     (uint32_t{b[2]} << 24) | (uint32_t{b[3]} << 16) | (uint32_t{b[4]} << 8) | b[5]}};
	}

	/// @brief Whether every packet has been given.
	[[nodiscard]] bool done() const { return started_ && position_ == payload_.size(); }

private:
	enum class Status : uint8_t { Complete = 0, Start = 1, Continue = 2, End = 3 };
	static constexpr size_t kChunkBytes = 6;

	static constexpr Status status_for(bool first, bool last) {
		if (first) {
			return last ? Status::Complete : Status::Start;
		}
		return last ? Status::End : Status::Continue;
	}

	std::span<const uint8_t> payload_;
	uint8_t group_;
	size_t position_ = 0;
	bool started_ = false; // an empty message still gives its one Complete packet
};

/// @brief Streams one SysEx message at a time on a (port, cable) as its queue has room.
///
/// `start` copies the message; each `pump` writes its next packets in batches of up to `kMaxBatch` until the End or
/// until the write refuses a single packet, so a message is never cut short: a full queue pauses it, and the next
/// pump goes on from there.
class SysexSender {
public:
	/// @brief The largest message, `F0` and `F7` included: what the USB queue held before.
	static constexpr size_t kCapacity = 3072;
	/// @brief The most packets one write takes. The device encodes a write with interrupts masked, about 1.6 µs a
	/// packet on the RZ/A1L: eight keep a write near 15 µs, well under the timed output's own longest lock (90 µs).
	static constexpr size_t kMaxBatch = 8;

	SysexSender() = default;
	// Its chunker reads its own buffer, so a copy would read the original's.
	SysexSender(const SysexSender&) = delete;
	SysexSender& operator=(const SysexSender&) = delete;

	/// @brief Takes a message made of @p head followed by @p tail, to go on @p group.
	/// @return False, taking nothing, while busy, when the message exceeds `kCapacity`, or when it is not framed by
	///         `F0` and `F7`.
	[[nodiscard]] bool start(std::span<const uint8_t> head, std::span<const uint8_t> tail, uint8_t group) {
		const size_t size = head.size() + tail.size();
		if (busy_ || size < 2 || size > kCapacity) {
			return false;
		}
		const uint8_t first = head.empty() ? tail.front() : head.front();
		const uint8_t last = tail.empty() ? head.back() : tail.back();
		if (first != 0xF0 || last != 0xF7) {
			return false;
		}
		std::ranges::copy(head, buffer_.begin());
		std::ranges::copy(tail, buffer_.begin() + static_cast<ptrdiff_t>(head.size()));
		size_ = size;
		chunker_.emplace(std::span<const uint8_t>{buffer_.data(), size_}, group);
		busy_ = true;
		return true;
	}

	/// @brief Takes the whole message @p sysex, to go on @p group.
	[[nodiscard]] bool start(std::span<const uint8_t> sysex, uint8_t group) { return start(sysex, {}, group); }

	/// @brief Writes the next packets through @p write (`bool(std::span<const Ump>)`), whole batches or none, until the
	///        End or a refused single packet. A refused batch is tried again at half its size; nothing advances on a
	///        refusal.
	template <typename Write>
	requires std::predicate<Write&, std::span<const Ump>>
	void pump(Write& write) {
		size_t limit = kMaxBatch;
		while (busy_) {
			Sysex7Chunker trial = *chunker_;
			size_t count = 0;
			while (count < limit) {
				const auto packet = trial.next();
				if (!packet) {
					break;
				}
				batch_[count++] = *packet;
			}
			if (write(std::span<const Ump>{batch_.data(), count})) {
				*chunker_ = trial;
				busy_ = !chunker_->done();
				limit = kMaxBatch;
			}
			else if (count > 1) {
				limit = count / 2;
			}
			else {
				return;
			}
		}
	}

	/// @brief Drops the message in progress, sent or not.
	void abandon() {
		busy_ = false;
		chunker_.reset();
	}

	/// @brief Whether a message is in progress.
	[[nodiscard]] bool busy() const { return busy_; }

private:
	std::array<uint8_t, kCapacity> buffer_{};
	size_t size_ = 0;
	std::optional<Sysex7Chunker> chunker_;
	std::array<Ump, kMaxBatch> batch_{};
	bool busy_ = false;
};

} // namespace deluge::midi
