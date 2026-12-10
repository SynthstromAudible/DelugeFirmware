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
/// @brief A param's per-kind behaviour (its knob mapping, middle detent, undo, interpolation) from the param tables,
/// keyed by (Kind, id): no collection object and no ModelStack. Render-callable: no allocation, no lock, no state.

#include "modulation/params/param.h"

#include <cstdint>

namespace deluge::modulation::params {

/// @brief The knob position (-64..64) that @p value of param @p id in a @p kind collection shows.
/// @details The param's table mapping. The exceptions to the table: a patch cable's depth maps as CableDepth, an
/// expression lane as Unipolar except the mono pitch bend (its table's, Standard), a MIDI CC as Standard; a row
/// with no table entry as Standard.
[[nodiscard]] int32_t knob_pos_for(Kind kind, int32_t id, int32_t value);

/// @brief The value of param @p id in a @p kind collection that knob position @p knob_pos sets: the inverse of
/// knob_pos_for().
[[nodiscard]] int32_t value_for_knob(Kind kind, int32_t id, int32_t knob_pos);

/// @brief Whether param @p id's knob in a @p kind collection marks its middle position: MiddleDetent on a patched or
/// unpatched row, always for a cable's depth, never for an arp, expression or MIDI CC lane.
/// @note The stutter rate's detent depends on its owner's stutter (detent_follows_stutter()).
[[nodiscard]] bool indicates_middle(Kind kind, int32_t id);

/// @brief Whether a change to param @p id in a @p kind collection with no automation is recorded for undo: true
/// unless an unpatched row has NoUndo (the tempo).
[[nodiscard]] bool records_unautomated_change(Kind kind, int32_t id);

/// @brief Whether param @p id's lane in a @p kind collection interpolates in floating point: an unpatched row with
/// FloatInterpolation (the song's tempo).
[[nodiscard]] bool interpolates_with_float(Kind kind, int32_t id);

/// @brief Whether param @p id's lane in a @p kind collection may interpolate between nodes: never an expression
/// lane's.
[[nodiscard]] bool may_interpolate(Kind kind, int32_t id);

/// @brief Whether param @p id's middle detent in a @p kind collection follows its owner's stutter rather than the
/// table: an unpatched set's stutter rate. Its caller asks deluge::model::stutterRateIndicatesMiddle() instead.
[[nodiscard]] bool detent_follows_stutter(Kind kind, int32_t id);

} // namespace deluge::modulation::params
