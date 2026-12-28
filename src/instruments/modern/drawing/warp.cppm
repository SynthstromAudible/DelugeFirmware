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

module;

#include "plugin/types/engine_drawing.h"

/// @file
/// @brief The warp engine's drawing data: one cycle of an oscillator through its slots, and the read path through its
/// table. Pure and scalar, on the UI task, into the caller's buffers; `values` is the row's params by id, as the
/// engine-view record's `params` holds them.
export module deluge.instruments.modern.drawing:warp;

import std.compat;
import deluge.instruments.modern.audio.rows;

export namespace deluge::instruments::modern::drawing {

/// @brief One point of a table's read path: across the cycle, back to front, and what it reads there.
struct TablePoint {
	float x;     ///< 0..1 across the cycle.
	float frame; ///< 0..1 from the table's first frame (the back) to its last.
	float value; ///< What it reads there, about ±1; 0 without a table.
};

/// @brief One cycle of oscillator @p osc (0 or 1) of @p sound, `live.size()` samples, through its two slots at the
/// row's depths and wets (@p live), and with both slots off (@p dry). A table shape reads at @p position, rotated by
/// @p angle_degrees on WAVETABLE_2D (the oscillator's settings: the row has no param for either yet). Both are scaled
/// by one factor when either peaks past 1, so they stay comparable and inside ±1. @p dry is as long as @p live.
/// @pre WarpRow::prepare() has run.
void warp_cycles(const modern::audio::rows::WarpRow::Sound& sound, std::span<const float> values, uint8_t osc,
                 std::span<float> live, std::span<float> dry, float position = 0.f, float angle_degrees = 0.f);

/// @brief The read path of oscillator @p osc of @p sound through its table, `out.size()` points over one cycle: on
/// WAVETABLE_2D the rotated read (x = ½ + u·cos θ, frame = mirror(position + u·sin θ), u from −½ to ½), otherwise
/// the flat read at @p position.
void warp_table_read(const modern::audio::rows::WarpRow::Sound& sound, uint8_t osc, float position, float angle_degrees,
                     std::span<TablePoint> out);

/// @brief Warp's overview: both oscillators, each warped cycle over its dry one.
[[nodiscard]] plugin::DrawingKind warp_overview();
/// @brief What warp shows while row param @p param_id (WarpParam) is turned: the cycle for a slot's depth or wet;
/// None for any other.
[[nodiscard]] plugin::DrawingKind warp_drawing_for(uint32_t param_id);

} // namespace deluge::instruments::modern::drawing
