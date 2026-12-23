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
/// @brief Per-sample parameter ramps over V (f32 or Pack<f32, N>): the replacement for stmlib's ParameterInterpolator.
/// @details A ramped parameter's current value is a field of the kernel's State; its per-sample step is a field of
/// the kernel's Block, computed in `prepare` from the new target as `ramp_step(target, value, ramp_inverse(n))`. The
/// step then reads `ramp_next(value, step)` once per sample: sample i of the block sees value + i·step, and the value
/// after the block's n samples is the target, to rounding. An event within a sample (a BLEP's edge) reads the value t
/// of the way through it with `ramp_subsample`.
export module deluge.dsp.fp.math:param_ramp;

import std.compat;
import deluge.dsp.core;

export namespace deluge::dsp::fp {

/// @brief 1/@p n as a ramp's per-sample fraction, 0 for an empty block (so the ramp steps nothing).
[[nodiscard]] inline f32 ramp_inverse(std::size_t n) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	return n == 0 ? 0.F : 1.F / static_cast<f32>(n);
}

/// @brief The per-sample step that takes @p value to @p target over the block: (target − value)·@p inv_n.
template <class V>
[[nodiscard]] [[gnu::always_inline]] inline V ramp_step(V target, V value, f32 inv_n) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	return (target - value) * V{inv_n};
}

/// @brief This sample's value, then @p value advanced by @p step.
template <class V>
[[nodiscard]] [[gnu::always_inline]] inline V ramp_next(V& value, V step) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	const V now = value;
	value = value + step;
	return now;
}

/// @brief The value @p t of the way through the sample that read @p value_before: value_before + step·t.
template <class V>
[[nodiscard]] [[gnu::always_inline]] inline V ramp_subsample(V value_before, V step, V t) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	return value_before + (step * t);
}

} // namespace deluge::dsp::fp
