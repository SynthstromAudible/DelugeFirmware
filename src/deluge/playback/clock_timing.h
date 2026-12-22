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

#include "plugin/types/sync.h"
#include "project/song_settings.h"

import std.compat;

namespace deluge::playback {

/// @brief What the clock plays: the song's settings as set, composed with what plays on its own (tempo automation, an
///        external clock's match). The render reads it in place of the record, which it never reads; nothing here is
///        saved.
struct ClockTiming {
	/// Audio samples per timer tick, as UQ32.32: the set tempo, or the tempo automation plays.
	uint64_t samples_per_timer_tick_big{uint64_t{1} << 32};
	/// The reciprocal of the tick length, so the clock path multiplies instead of divides.
	int32_t inverse_samples_per_timer_tick{0};
	/// The clock scale as set: orders of magnitude (log2) the inside world runs faster than input ticks.
	int32_t clock_scale{0};
	/// Sync scaling's offset to the displayed tempo's magnitude, as set.
	int32_t offset_from_bpm{0};
	/// What matching an external clock adds to the clock scale: never set, never saved.
	int32_t match_adjustment{0};
	/// Whether the tick length is tempo automation's, not the set tempo.
	bool tempo_from_automation{false};
	int8_t swing_amount{0};
	plugin::SyncLevel swing_interval{plugin::SyncLevel::None};

	/// @return Orders of magnitude the inside world runs faster than input ticks: the clock scale with the match.
	[[nodiscard]] constexpr int32_t inside_world_tick_magnitude() const { return clock_scale + match_adjustment; }
	/// @return The inside world's magnitude with sync scaling's offset.
	[[nodiscard]] constexpr int32_t input_tick_magnitude() const {
		return inside_world_tick_magnitude() + offset_from_bpm;
	}

	/// @return The reciprocal the clock keeps of @p samples_per_timer_tick_big.
	[[nodiscard]] static constexpr int32_t inverse_of(uint64_t samples_per_timer_tick_big) {
		return static_cast<int32_t>((uint64_t{1} << 63) / ((samples_per_timer_tick_big * 3) >> 1));
	}

	/// @return The clock @p settings play with nothing playing on its own.
	[[nodiscard]] static ClockTiming of(const project::SongSettings& settings) {
		return {.samples_per_timer_tick_big = settings.samples_per_timer_tick_big,
		        .inverse_samples_per_timer_tick = inverse_of(settings.samples_per_timer_tick_big),
		        .clock_scale = settings.clock_scale,
		        .offset_from_bpm = settings.sync_scaling.offset_from_bpm,
		        .match_adjustment = 0,
		        .tempo_from_automation = false,
		        .swing_amount = settings.groove.swing_amount,
		        .swing_interval = settings.groove.swing_interval};
	}

	bool operator==(const ClockTiming&) const = default;
};

} // namespace deluge::playback
