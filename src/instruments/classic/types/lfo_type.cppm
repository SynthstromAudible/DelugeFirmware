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

export module deluge.instruments.classic.types:lfo_type;

import std.compat;

export namespace deluge::instruments::classic::types {

/// @brief An LFO's shape.
enum class LFOType : uint8_t {
	Sine,
	Triangle,
	Square,
	Saw,
	SampleAndHold,
	RandomWalk,
	Warbler,
};

/// @brief Whether a transport resync of a synced LFO keeps its random waves' state or starts them afresh (playback
/// start, a song swap).
enum class LfoResync : uint8_t { KeepState, ResetState };

/// @brief A global LFO resync asked for off the render tier: one word the render takes at the sound's next block, so
/// the render alone writes the LFO. A reset outranks a keep, and a later keep never weakens a waiting reset.
class LfoResyncRequest {
public:
	/// @brief Asks for @p kind. On the render tier (@p on_render) @p apply runs it at once; elsewhere it waits, merged
	/// with any request not yet taken, for the render's next block.
	template <typename Apply>
	constexpr void ask(LfoResync kind, bool on_render, Apply&& apply) {
		if (on_render) {
			std::forward<Apply>(apply)(kind);
		}
		else {
			request(kind);
		}
	}

	/// @brief Runs the waiting request through @p apply, which clears it. Off the render tier (@p on_render false) it
	/// keeps waiting: the render alone writes the LFO.
	template <typename Apply>
	constexpr void apply_waiting(bool on_render, Apply&& apply) {
		if (!on_render) {
			return;
		}
		if (const auto kind = take()) {
			std::forward<Apply>(apply)(*kind);
		}
	}

	/// @brief Asks for @p kind, merged with any request not yet taken.
	constexpr void request(LfoResync kind) {
		word_.fetch_or(kind == LfoResync::ResetState ? kReset : kKeep, std::memory_order_release);
	}

	/// @brief The request waiting, if any, which it clears.
	[[nodiscard]] constexpr std::optional<LfoResync> take() {
		if (word_.load(std::memory_order_relaxed) == kNone) {
			return std::nullopt;
		}
		const uint8_t word = word_.exchange(kNone, std::memory_order_acquire);
		if (word == kNone) {
			return std::nullopt;
		}
		return (word & kReset) != 0 ? LfoResync::ResetState : LfoResync::KeepState;
	}

private:
	/// Bits: a keep asked for, a reset asked for. A reset outranks a keep, whichever came first.
	static constexpr uint8_t kNone = 0;
	static constexpr uint8_t kKeep = 1;
	static constexpr uint8_t kReset = 2;
	std::atomic<uint8_t> word_{kNone};
};

} // namespace deluge::instruments::classic::types
