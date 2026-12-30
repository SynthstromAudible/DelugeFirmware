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
/// @brief The resonator's drawing data: the picked string as it rings, and where its decay reaches −60 dB. Pure and
/// scalar, on the UI task, into the caller's buffers; `values` is the row's params by id.
export module deluge.instruments.modern.drawing:resonator;

import std.compat;

export namespace deluge::instruments::modern::drawing {

/// @brief The string's displacement @p seconds_since_strike after the strike at @p level, `displacement.size()`
/// points from bridge to bridge: harmonic n weighted by sin(nπ·position)/n², each falling at the loop's rate for it
/// (the loop gain from the decay, the damping FIR from the brightness, at a reference pitch). Within ±@p level; 0 at
/// both ends.
void resonator_string(std::span<const float> values, float seconds_since_strike, float level,
                      std::span<float> displacement);

/// @return Where the decay reaches −60 dB across the drawing, 0..1: the drawing's time axis is logarithmic over the
/// decay param's range, so the point moves evenly as the knob turns.
[[nodiscard]] float resonator_decay_point(std::span<const float> values);

/// @brief The resonator's overview: its kind's drawing (String, the only kind yet: the string between two bridges).
[[nodiscard]] plugin::DrawingKind resonator_overview();
/// @brief What the resonator shows while row param @p param_id is turned: the first modes for position, the decay
/// from the strike for decay; None for any other.
[[nodiscard]] plugin::DrawingKind resonator_drawing_for(uint32_t param_id);

} // namespace deluge::instruments::modern::drawing
