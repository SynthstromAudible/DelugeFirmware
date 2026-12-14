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
/// @brief The gold knob's arithmetic: position (-64..64) to stored word and back, and the turn.

#include "plugin/types/param.h"
#include "project/param_address.h"

#include <cstdint>

namespace deluge::ui::controls {

/// @brief How far a gold knob turns: a cable's depth reaches further down, a MIDI CC stops short of the top.
enum class KnobKind : uint8_t { Param, Cable, MidiCc };

/// @brief The kind of knob @p address is turned by.
[[nodiscard]] KnobKind knob_kind(const project::ParamAddress& address);

/// @brief The gold knob's position (-64..64) for @p value of the param at @p address.
/// @param address The param.
/// @param info    Its descriptor row; null for a cable, an expression dimension or a MIDI CC.
/// @param value   The stored word.
/// @return The knob position.
[[nodiscard]] int32_t knob_pos_of(const project::ParamAddress& address, const plugin::ParamInfo* info, int32_t value);

/// @brief The stored word a gold knob at @p knob_pos sets the param at @p address to.
/// @param address  The param.
/// @param info     Its descriptor row; null for a cable, an expression dimension or a MIDI CC.
/// @param knob_pos The knob position.
/// @return The stored word.
[[nodiscard]] int32_t value_of_knob(const project::ParamAddress& address, const plugin::ParamInfo* info,
                                    int32_t knob_pos);

/// @brief Whether the knob's indicator blinks at the param's middle value.
/// @param address           The param.
/// @param info              Its descriptor row; null for a cable, an expression dimension or a MIDI CC.
/// @param stutter_quantized Whether the owner's stutter (or the song's, when it uses the song's) is quantized.
/// @param stuttering        Whether a stutter is playing.
/// @return True for a cable, a row marked indicates_middle, and a stutter rate unless quantized and not playing.
[[nodiscard]] bool indicates_middle(const project::ParamAddress& address, const plugin::ParamInfo* info,
                                    bool stutter_quantized, bool stuttering);

/// @brief Whether the param at @p address is centred on zero: a bipolar row, a cable's depth, or pitch bend.
[[nodiscard]] bool bipolar(const project::ParamAddress& address, const plugin::ParamInfo* info);

/// @brief The knob position of a @p kind knob's centre: a cable's at -64, where its depth is 0; every other at 0.
[[nodiscard]] constexpr int32_t centre_of(KnobKind kind) {
	return kind == KnobKind::Cable ? -64 : 0;
}

/// @brief @p target, or @p centre when a turn from @p previous to @p target crosses or reaches it: an accelerated turn
///        lands on a centred param's middle on the way across (main #5391's `ContinuousEncoder::stopAtCenter`).
[[nodiscard]] constexpr int32_t stop_at_centre(int32_t previous, int32_t target, int32_t centre) {
	const bool crosses = (previous < centre && target > centre) || (previous > centre && target < centre);
	return crosses ? centre : target;
}

/// @brief The knob position after a turn of @p offset from @p knob_pos: clamped below at -64 (a cable's at -192),
///        or wherever it already is lower, and above at 64 (a MIDI CC's at 63); stopped on the centre on the way
///        across when the knob @p shows_middle (`indicates_middle`).
[[nodiscard]] int32_t turn(KnobKind kind, int32_t knob_pos, int32_t offset, bool shows_middle = false);

/// @brief A cable's knob position (-192..64) folded onto its indicator, centred on 64 and reaching it only at 0.
[[nodiscard]] int32_t fold_cable(int32_t knob_pos);

} // namespace deluge::ui::controls
