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
/// @brief The Wavetable FM engine's drawing data: its grid, and a carrier's cycle with and without one edge. Pure and
/// scalar, on the UI task, into the caller's buffers; `values` is the row's params by id.
export module deluge.instruments.modern.drawing:wfm;

import std.compat;
import deluge.instruments.modern.audio.rows;

export namespace deluge::instruments::modern::drawing {

/// @brief The grid from the row's @p values: @p depth `[6·from + to]` the phase depths (0..1), @p output each
/// operator's output level (0..1), @p carriers a bit per operator heard (output above 0). A NaN reads 0.
void wfm_grid(std::span<const float> values, std::array<float, 36>& depth, std::array<float, 6>& output,
              uint8_t& carriers);

/// @brief One note cycle of operator @p to, `with.size()` samples, with its phase sends (@p with) and with every send
/// but the one from @p from (@p without). Each sending operator is read alone, at its ratio, its envelope full; a
/// send to itself is the operator's own feedback. A fixed operator draws at the note's pitch. A cell @p sound has
/// off, or an operator it has off, sends nothing. @pre WfmRow::prepare() has run.
void wfm_edge_cycles(const modern::audio::rows::WfmRow::Sound& sound, std::span<const float> values, uint8_t from,
                     uint8_t to, std::span<float> with, std::span<float> without);

/// @brief Wavetable FM's overview: the from→to grid with each carrier's output.
[[nodiscard]] plugin::DrawingKind wfm_overview();
/// @brief What Wavetable FM shows while row param @p param_id is turned: an operator's position its ridgeline, a
/// phase depth the carrier's cycle with and without the edge, a position depth its signed depth; None for any other.
[[nodiscard]] plugin::DrawingKind wfm_drawing_for(uint32_t param_id);

} // namespace deluge::instruments::modern::drawing
