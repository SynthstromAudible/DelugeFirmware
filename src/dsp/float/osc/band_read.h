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

#include "dsp/core/pack_f32.h"
#include "dsp/core/sample.h"
#include "dsp/float/osc/saw_bands.h"
#include "dsp/float/osc/u32_pack.h"

#include <cstddef>
#include <cstdint>

/// @file
/// @brief read_band: one band of a band-limited set read at a u32 phase by linear interpolation.
namespace deluge::dsp::fp {

/// @brief The band starting at @p band_start in @p table, @p bits = log2 of its size, read at @p phase: the index from
/// the phase's top @p bits bits, the next sample's share from the rest. A band's repeated last sample keeps the top of
/// the cycle inside it.
/// @tparam V f32, or Pack<f32, N> with a band, a size and a phase per lane (two gathers).
/// @return The interpolated sample.
template <class V>
[[nodiscard]] [[gnu::always_inline]] inline V read_band(const f32* table, U32Of<V> band_start, U32Of<V> bits,
                                                        U32Of<V> phase) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	using P = U32Of<V>;
	const P index = band_start + (phase >> (P{uint32_t{32}} - bits));
	const V frac = to_unit(phase << bits);
	const V a = gather_at(table, index);
	const V b = gather_at(table, index + P{uint32_t{1}});
	return mul_add(a, frac, b - a);
}

} // namespace deluge::dsp::fp
