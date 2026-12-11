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

#include "dsp/core/kernel.h"
#include "dsp/core/pack_f32.h"
#include "dsp/core/sample.h"
#include "dsp/float/math/param_ramp.h"

#include <algorithm>
#include <cstddef>
#include <tuple>
#include <type_traits>

/// @file
/// @brief fp::BitCrush: the layered drum's BIT stage, a quantiser to a whole number of levels.
namespace deluge::dsp::fp {

/// @brief `out = round(N·x)/N`: x quantised to steps of 1/N, rounded half away from zero. A
/// processor; stateless but for its ramp.
/// @details N (`levels`) ramps per sample and is rounded to a whole number each sample; the voicing maps the layered
/// drum's BIT knob to its whole-number levels, 2^24 − 1 (a float's own resolution, so no audible step) down to 6. The
/// input is held to ±2 (NaN taking −2); 1/N is the pack's refined reciprocal, so no lane divides.
struct BitCrush {
	using value_type = f32; ///< A sample.
	using step_type = f32;  ///< One step per sample.

	/// The most levels: 2^24 − 1.
	static constexpr f32 kMost = 16777215.F;

	/// @brief What the owner sets, once per block.
	struct Settings {
		f32 levels = kMost; ///< N, [1, 2^24 − 1]; NaN takes 1.
	};

	/// @brief The clamped levels, over V.
	template <class V>
	struct CoefficientsT {
		V levels{}; ///< N's target.
		// NOLINTNEXTLINE(readability-identifier-naming): `fields` is the name poly_kernel requires.
		static constexpr auto fields = std::tuple{&CoefficientsT::levels};
	};
	using Coefficients = CoefficientsT<f32>;

	/// @brief The ramped levels, over V.
	template <class V>
	struct StateT {
		V levels{};  ///< N, ramping.
		V started{}; ///< 0 until the first block, which starts the ramp at its target.
		// NOLINTNEXTLINE(readability-identifier-naming): `fields` is the name poly_kernel requires.
		static constexpr auto fields = std::tuple{&StateT::levels, &StateT::started};
	};
	using State = StateT<f32>;

	/// @brief The ramp's per-sample step, over V.
	template <class V>
	struct BlockT {
		V levels; ///< Its step.
	};
	using Block = BlockT<f32>;

	/// @brief The clamped levels.
	[[nodiscard]] static Coefficients coefficients(const Settings& settings) {
		return {.levels = settings.levels >= 1.F ? std::min(settings.levels, kMost) : 1.F};
	}

	/// @brief The ramp's step to this block's target over @p n samples; the first block starts at the target.
	template <class V>
	[[nodiscard]] static BlockT<V> prepare(const CoefficientsT<V>& c, StateT<V>& s, std::size_t n) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		s.levels = select(s.started < V{0.5F}, c.levels, s.levels);
		s.started = V{1.F};
		return {.levels = ramp_step(c.levels, s.levels, ramp_inverse(n))};
	}

	/// @brief One sample over V.
	template <class V>
	[[nodiscard]] [[gnu::always_inline]] static V step(const CoefficientsT<V>& /*c*/, const BlockT<V>& b, StateT<V>& s,
	                                                   std::type_identity_t<V> x) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		const V levels = round_half_up(ramp_next(s.levels, b.levels));
		const V input = min(select(x > V{-2.F}, x, V{-2.F}), V{2.F});
		const V scaled = abs(input * levels);
		const V steps = round_half_up(scaled);
		// steps·−1, not 0 − steps: the latter is +0 for a zero step, but −0 where the build assumes no signed zeros.
		return select(input < V{0.F}, steps * V{-1.F}, steps) * reciprocal(levels);
	}

	/// @brief Moves @p s on one sample exactly as step does (its levels' ramp; `started` is prepare's), computing no
	/// output: SampleLanes' hook.
	template <class V>
	[[gnu::always_inline]] static void advance(const BlockT<V>& b, StateT<V>& s) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		static_cast<void>(ramp_next(s.levels, b.levels));
	}

private:
	/// @p a (>= 0) rounded half up; from 2^23 a float is a whole number already.
	template <class V>
	[[nodiscard]] [[gnu::always_inline]] static V round_half_up(V a) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		constexpr f32 kWhole = 8388608.F;
		return select(a >= V{kWhole}, a, trunc_nonnegative(min(a + V{0.5F}, V{kWhole - 1.F})));
	}
};

static_assert(processor_kernel<BitCrush>);

} // namespace deluge::dsp::fp
