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

import deluge.instruments.modern.audio.pool;

#include <bit>
#include <cstdint>

/// @file
/// @brief The row specs' comparison of a filter/amp block, field by field.

namespace deluge::test {

/// @brief Whether one filter/amp block @p a equals @p b field by field, bit for bit (the SVF's mode byte is padded,
/// so not by memcmp); @p lane reads a field of @p a as its bits.
template <class A, class Lane>
[[nodiscard]] bool filter_amp_is(const A& a, const instruments::modern::audio::pool::FilterAmpStage::BlockT<float>& b,
                                 const Lane& lane) {
	const auto bits = [](float x) { return std::bit_cast<uint32_t>(x); };
	return lane(a.svf.k) == bits(b.svf.k) && lane(a.svf.a1) == bits(b.svf.a1) && lane(a.svf.a2) == bits(b.svf.a2)
	       && lane(a.svf.a3) == bits(b.svf.a3) && lane(a.gain) == bits(b.gain) && lane(a.level) == bits(b.level)
	       && lane(a.colour) == bits(b.colour) && lane(a.short_decay) == bits(b.short_decay)
	       && lane(a.decay_tail) == bits(b.decay_tail) && lane(a.attack) == bits(b.attack);
}

} // namespace deluge::test
