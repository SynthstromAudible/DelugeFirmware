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

#include "dsp/core/pack.h"
#include "dsp/core/pack_f32.h"
#include "dsp/core/sample.h"
#include "dsp/float/osc/u32_pack.h"

#include <cstddef>
#include <cstdint>

/// @file
/// @brief The warps that rewrite a phase or an increment: FM, PM, sync, and the pulse-width family.
/// @details Stateless; the caller owns the phasor. Each is written once over a phase type P (uint32_t or U32Pack<N>)
/// and a signal type V (f32 or Pack<f32, N>), so a lane's result is the scalar kernel's bit for bit.
namespace deluge::dsp::fp::warp {

/// @brief @p inc · (1 + @p signal · @p depth): linear FM. Through zero (signal · depth < −1) the phase runs backwards.
/// @param inc The increment, below half a cycle.
/// @param signal The modulator, about ±1.
/// @param depth The FM depth, ≥ 0.
/// @return The increment for this sample.
template <class P, class V>
[[nodiscard]] [[gnu::always_inline]] inline P fm_linear(P inc, V signal, V depth) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	return inc + phase_of((to_unit(inc) * signal) * depth);
}

/// @brief @p phase moved by @p signal · @p depth cycles: phase modulation.
/// @return The moved phase, wrapped.
template <class P, class V>
[[nodiscard]] [[gnu::always_inline]] inline P pm(P phase, V signal, V depth) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	return phase + phase_of(signal * depth);
}

/// @brief @p from moved a share @p wet of the shorter way round to @p to: a read warp's dry/wet.
template <class P, class V>
[[nodiscard]] [[gnu::always_inline]] inline P toward(P from, P to, V wet) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	return from + phase_of(to_signed_unit(to - from) * wet);
}

/// @brief Whether a phasor that stepped from @p before to @p after wrapped. For positive increments below a cycle.
/// @return A bool for a scalar phase, a Mask for a pack.
template <class P>
[[nodiscard]] [[gnu::always_inline]] inline auto wrapped(P before, P after) {
	return after < before;
}

/// @brief Whether a signal that went from @p before to @p after crossed zero rising: `before ≤ 0 < after`.
[[nodiscard]] [[gnu::always_inline]] inline bool rising(f32 before, f32 after) {
	return before <= 0.f && after > 0.f;
}
/// @brief Each lane's rising zero crossing, as the scalar @ref rising.
template <std::size_t N>
[[nodiscard]] [[gnu::always_inline]] inline Mask<N> rising(Pack<f32, N> before, Pack<f32, N> after) {
	return (before <= Pack<f32, N>{0.f}) & (after > Pack<f32, N>{0.f});
}

/// @brief 0 where @p trigger holds, else @p phase: a hard-sync reset.
/// @param trigger A bool for a scalar phase, a Mask for a pack.
template <class P, class M>
[[nodiscard]] [[gnu::always_inline]] inline P sync_reset(P phase, M trigger) {
	return select(trigger, P{uint32_t{0}}, phase);
}

/// @brief The cycle squeezed into its first @p width: phase / width there, 0 after.
/// @param width In (0, 1].
/// @param inv_width 1 / @p width, computed once per block by the caller.
template <class P, class V>
[[nodiscard]] [[gnu::always_inline]] inline P pw_squeeze(P phase, V width, V inv_width) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	const V u = to_unit(phase);
	return select(u < width, phase_of(u * inv_width), P{uint32_t{0}});
}

/// @brief The cycle bent around @p mid: 0 → 0.5 over [0, mid), 0.5 → 1 over [mid, 1), each piece linear.
/// @param mid In (0, 1).
/// @param rise 0.5 / @p mid, computed once per block by the caller.
/// @param fall 0.5 / (1 − @p mid), computed once per block by the caller.
template <class P, class V>
[[nodiscard]] [[gnu::always_inline]] inline P pw_asym(P phase, V mid, V rise, V fall) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	const V u = to_unit(phase);
	const V bent = select(u < mid, u * rise, mul_add(V{0.5f}, u - mid, fall));
	return phase_of(bent);
}

/// @brief @p phase · (@p k_whole + @p k_frac), wrapped: a whole ratio exactly (the u32 product wraps), the fraction
/// to 2^−24 of a cycle.
template <class P, class V>
[[nodiscard]] [[gnu::always_inline]] inline P pw_harmonic(P phase, P k_whole, V k_frac) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	return (phase * k_whole) + phase_of(to_unit(phase) * k_frac);
}

} // namespace deluge::dsp::fp::warp
