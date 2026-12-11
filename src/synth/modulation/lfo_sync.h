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

/// @file
/// @brief A synced LFO's arithmetic: its phase increment, its period in ticks, and the phase a resync moves it to.

#include "dsp/core/fixed_point.h"
#include "plugin/types/sync.h"

#include <cstdint>
#include <optional>

namespace deluge::synth {

/// @return The phase a synced LFO moves each frame: the transport's tick inverse shifted down by the level, a
/// triplet's ×3/2 and a dotted's ×2/3 (integer, as the transport's tick maths is).
/// @param tick_inverse The transport's internal tick inverse.
/// @param level The note length the LFO is synced to (not None).
/// @param type Even, triplet or dotted.
[[nodiscard]] constexpr uint32_t synced_phase_increment(uint32_t tick_inverse, plugin::SyncLevel level,
                                                        plugin::SyncType type) {
	uint32_t increment = tick_inverse >> (plugin::kMaxSyncLevel - plugin::index_of(level));
	switch (type) {
	case plugin::SyncType::Even:
		break;
	case plugin::SyncType::Triplet:
		increment = increment * 3 / 2;
		break;
	case plugin::SyncType::Dotted:
		increment = increment * 2 / 3;
		break;
	}
	return increment;
}

/// @return How many internal ticks one period of a synced LFO lasts: three 256th-note ticks per 256th, a triplet's
/// ×2/3 and a dotted's ×3/2.
/// @param level The note length the LFO is synced to (not None).
/// @param type Even, triplet or dotted.
[[nodiscard]] constexpr uint32_t synced_period_ticks(plugin::SyncLevel level, plugin::SyncType type) {
	uint32_t ticks = 3U << (plugin::kMaxSyncLevel - plugin::index_of(level));
	switch (type) {
	case plugin::SyncType::Even:
		break;
	case plugin::SyncType::Triplet:
		ticks = ticks * 2 / 3;
		break;
	case plugin::SyncType::Dotted:
		ticks = ticks * 3 / 2;
		break;
	}
	return ticks;
}

/// @return The phase a synced LFO restarted at its period's start moves on by to stand where the transport is: the
/// share of the period the time since the period began makes, as a phase word; none at the first tick or exactly on
/// a period's start.
/// @param level The note length the LFO is synced to (not None).
/// @param type Even, triplet or dotted.
/// @param last_tick_done The transport's last internal tick done.
/// @param time_since_last_tick The frames since that tick.
/// @param time_per_tick The frames per internal tick.
[[nodiscard]] inline std::optional<dsp::UQ<32>> resync_phase(plugin::SyncLevel level, plugin::SyncType type,
                                                             int64_t last_tick_done, uint32_t time_since_last_tick,
                                                             uint32_t time_per_tick) {
	if (last_tick_done == 0 && time_since_last_tick == 0) {
		return std::nullopt;
	}
	const uint32_t period_ticks = synced_period_ticks(level, type);
	// The modulus is a 16-bit period, as it always was
	const auto offset_ticks =
	    static_cast<uint32_t>(static_cast<uint64_t>(last_tick_done) % static_cast<uint16_t>(period_ticks));
	if (time_since_last_tick == 0 && offset_ticks == 0) {
		return std::nullopt;
	}
	const uint32_t time_per_period = period_ticks * time_per_tick;
	const uint32_t offset_time = (offset_ticks * time_per_tick) + time_since_last_tick;
	// Raw: the offset's share of the period, in floating point, as a phase word
	return dsp::UQ<32>::from_raw(
	    static_cast<uint32_t>(static_cast<float>(offset_time) / static_cast<float>(time_per_period) * 4294967296.F));
}

} // namespace deluge::synth
