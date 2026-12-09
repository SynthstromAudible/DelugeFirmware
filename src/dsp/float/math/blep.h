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

/// @file
/// @brief The polyBLEP residuals over V (f32 or Pack<f32, N>): the corrections an event-BLEP oscillator adds to the
/// sample an edge falls in and to the next. Heavily based on Mutable Instruments' code, copyright 2017 Emilie Gillet
/// (MIT License): stmlib/dsp/polyblep.h, in its arithmetic order.
/// @details t in [0, 1) is how far into the sample the event fell, as a fraction of the sample. A step of height h
/// adds h·this_blep(t) to this sample and h·next_blep(t) to the next; a slope change of height h (per sample) adds h
/// times the integrated forms.
namespace deluge::dsp::fp {

/// @brief The step residual in the sample the step falls in: t²/2.
template <class V>
[[nodiscard]] [[gnu::always_inline]] inline V this_blep(V t) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	return V{0.5F} * t * t;
}

/// @brief The step residual in the following sample: −(1 − t)²/2.
template <class V>
[[nodiscard]] [[gnu::always_inline]] inline V next_blep(V t) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	const V u = V{1.0F} - t;
	return V{-0.5F} * u * u;
}

/// @brief The slope-change residual in the following sample: 3/16 − t/2 + 3t²/8 − t⁴/16.
template <class V>
[[nodiscard]] [[gnu::always_inline]] inline V next_integrated_blep(V t) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	const V t1 = V{0.5F} * t;
	const V t2 = t1 * t1;
	const V t4 = t2 * t2;
	return V{0.1875F} - t1 + V{1.5F} * t2 - t4;
}

/// @brief The slope-change residual in the sample the change falls in: next_integrated_blep(1 − t).
template <class V>
[[nodiscard]] [[gnu::always_inline]] inline V this_integrated_blep(V t) {
	return next_integrated_blep(V{1.0F} - t);
}

} // namespace deluge::dsp::fp
