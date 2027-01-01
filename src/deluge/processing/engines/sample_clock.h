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

import std.compat;

namespace AudioEngine {

/// @brief [any] The render's sample clock: the output frames rendered since boot.
///
/// The render is its one writer, advancing it once per block; any tier reads it, a whole value, with no order to other
/// memory. A reader that pairs it with another value read between the same two renders reads it again to check none
/// ran in between (PlaybackHandler::inputTick()). It reads as the frame count it is wherever one is wanted.
class SampleClock {
public:
	SampleClock() = default;
	SampleClock(const SampleClock&) = delete;
	SampleClock& operator=(const SampleClock&) = delete;

	/// @brief [any] The clock now.
	[[nodiscard]] uint32_t now() const noexcept { return frames_.load(std::memory_order_relaxed); }
	// NOLINTNEXTLINE(google-explicit-constructor): the clock reads as its frame count, as the plain count it replaced
	// did
	operator uint32_t() const noexcept { return now(); }
	/// @brief [audio] The render has rendered @p frames more (a host harness driving the clock moves it the same way).
	///        Not an atomic add: the render is the one writer.
	SampleClock& operator+=(uint32_t frames) noexcept {
		frames_.store(now() + frames, std::memory_order_relaxed);
		return *this;
	}
	/// @brief [audio] Set the clock to @p frames: a host harness's, standing in for the render.
	SampleClock& operator=(uint32_t frames) noexcept {
		frames_.store(frames, std::memory_order_relaxed);
		return *this;
	}

private:
	std::atomic<uint32_t> frames_{0};
};

} // namespace AudioEngine
