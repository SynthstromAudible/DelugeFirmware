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

/// @file
/// @brief A synced LFO's arithmetic: its phase increment, its period in ticks, and the phase a resync moves it to.
module;

#include "plugin/types/sync.h"

export module deluge.instruments.classic.audio.modulation:lfo_sync;

import std.compat;
import deluge.dsp.core;
import deluge.instruments.classic.state;

namespace deluge::instruments::classic::audio::modulation::detail {

/// @return The level's shift: a synced period is 3·2^k ticks even, 2^(k+1) triplet, 9·2^(k−1) dotted (4 at k = 0).
[[nodiscard]] constexpr int32_t level_shift(plugin::SyncLevel level) {
	return plugin::kMaxSyncLevel - plugin::index_of(level);
}

/// @return The low @p bits bits of @p ticks.
[[nodiscard]] constexpr uint32_t low_bits(uint64_t ticks, int32_t bits) {
	return static_cast<uint32_t>(ticks & ((uint64_t{1} << bits) - 1));
}

/// @return @p x modulo the constant @p M, from 32-bit halves: 2^32 is @p two32_mod_m modulo @p M.
template <uint32_t M, uint32_t two32_mod_m>
[[nodiscard]] constexpr uint32_t fold_mod(uint64_t x) {
	const uint32_t high = static_cast<uint32_t>(x >> 32) % M;
	const uint32_t low = static_cast<uint32_t>(x) % M;
	return ((high * two32_mod_m) + low) % M;
}

/// @return Where @p ticks stands in its synced period, without a division by a variable: a mask and a constant
/// remainder of the shifted count.
[[nodiscard]] constexpr uint32_t ticks_into_period(uint64_t ticks, int32_t k, plugin::SyncType type) {
	switch (type) {
	case plugin::SyncType::Triplet:
		return low_bits(ticks, k + 1);
	case plugin::SyncType::Dotted:
		if (k == 0) {
			return low_bits(ticks, 2);
		}
		return (fold_mod<9, 4>(ticks >> (k - 1)) << (k - 1)) | low_bits(ticks, k - 1);
	case plugin::SyncType::Even:
		break;
	}
	return (fold_mod<3, 1>(ticks >> k) << k) | low_bits(ticks, k);
}

} // namespace deluge::instruments::classic::audio::modulation::detail

export namespace deluge::instruments::classic::audio::modulation {

/// @brief Where the transport stands: its last internal tick done and the frames since.
struct TransportPlace {
	int64_t last_tick = 0;          ///< The transport's last internal tick done.
	uint32_t frames_since_tick = 0; ///< Frames since that tick.
	uint32_t frames_per_tick = 0;   ///< Frames an internal tick lasts.
};

/// @return The phase a synced LFO moves each frame, in cycles: the transport's tick inverse shifted down by the level,
/// a triplet's ×3/2 and a dotted's ×2/3, in the transport's integer tick arithmetic.
/// @param lfo The LFO's settings; its sync level is not None.
/// @param tick_inverse Cycles a frame of a 3-tick period: the transport's 2^32 / (3 · frames per tick), UQ0.32.
[[nodiscard]] constexpr dsp::UQ<32> synced_increment(const state::LfoState& lfo, dsp::UQ<32> tick_inverse) {
	// Raw: the transport's integer tick arithmetic, on the increment's word, wrapping as it does
	uint32_t word = scale_shr_floor(tick_inverse, detail::level_shift(lfo.sync_level)).raw();
	switch (lfo.sync_type) {
	case plugin::SyncType::Triplet:
		word = word * 3 / 2;
		break;
	case plugin::SyncType::Dotted:
		word = word * 2 / 3;
		break;
	case plugin::SyncType::Even:
		break;
	}
	return dsp::UQ<32>::from_raw(word);
}

/// @return How many internal ticks one period of a synced LFO lasts: three 256th-note ticks per 256th, a triplet's
/// ×2/3 and a dotted's ×3/2.
/// @param lfo The LFO's settings; its sync level is not None.
[[nodiscard]] constexpr uint32_t synced_period_ticks(const state::LfoState& lfo) {
	const uint32_t ticks = 3U << detail::level_shift(lfo.sync_level);
	switch (lfo.sync_type) {
	case plugin::SyncType::Triplet:
		return ticks * 2 / 3;
	case plugin::SyncType::Dotted:
		return ticks * 3 / 2;
	case plugin::SyncType::Even:
		break;
	}
	return ticks;
}

/// @return The phase, in cycles, a synced LFO restarted at its period's start moves on by to stand where the
/// transport is: the time since the period began as a share of the period; none (0) at the first tick or exactly on
/// a period's start. A share of a period or more (the frames since the tick reaching a tick) moves by its fraction.
/// @param lfo The LFO's settings; its sync level is not None.
/// @param place Where the transport stands.
[[nodiscard]] constexpr dsp::UQ<32> resync_offset(const state::LfoState& lfo, const TransportPlace& place) {
	if (place.last_tick == 0 && place.frames_since_tick == 0) {
		return {};
	}
	const uint32_t offset_ticks = detail::ticks_into_period(static_cast<uint64_t>(place.last_tick),
	                                                        detail::level_shift(lfo.sync_level), lfo.sync_type);
	if (place.frames_since_tick == 0 && offset_ticks == 0) {
		return {};
	}
	const uint32_t frames_per_period = synced_period_ticks(lfo) * place.frames_per_tick;
	const uint32_t offset_frames = (offset_ticks * place.frames_per_tick) + place.frames_since_tick;
	const float share = static_cast<float>(offset_frames) / static_cast<float>(frames_per_period);
	// The fraction of a turn: below 1 it is the share exactly, and its product with 2^32 stays below 2^32
	const float turn = share - std::floor(share);
	return dsp::UQ<32>::from_raw(static_cast<uint32_t>(turn * 4294967296.F)); // Raw: a float share as a phase word
}

} // namespace deluge::instruments::classic::audio::modulation
