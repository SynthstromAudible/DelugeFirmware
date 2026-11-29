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
#include "dsp/core/stereo_of.h"
#include "dsp/float/filter/svf.h"
#include "dsp/float/math/detail.h"
#include "dsp/float/math/param_ramp.h"

#include <algorithm>
#include <cstddef>
#include <tuple>
#include <type_traits>

/// @file
/// @brief fp::SvfLowHigh: an SVF whose coefficients ramp across the block, giving low- and high-pass from one state, in
/// float, written once over its value type.
namespace deluge::dsp::fp {

/// @brief fp::Svf's topology (@ref svf_tick), its low-pass v2 and high-pass x − k·v1 − v2 from one state, with k and
/// the three gains ramped per sample from the last block's to this block's. A processor with a stereo output
/// {low-pass, high-pass}.
/// @details The sibling of fp::Svf that MI's VA-VCF needs: its two-stage filter reads both outputs, sweeps fast
/// and reaches Q 48.5. Each block's targets are fp::Svf's own arithmetic (g = tan(π·fc) in double, k = 1/Q, a1 =
/// 1/(1 + g(g + k)), a2 = g·a1, a3 = g·a2), computed per lane on configure, so with no ramp active (a block's targets
/// equal to the last's) the outputs are fp::Svf's LOW_PASS and HIGH_PASS bit for bit. A fresh state (a1 = 0, never a
/// real value) takes its targets at once rather than ramping in from zero. Each coefficient's ramp lies between two
/// stable settings, and the spec holds it stable while the settings jump between the clamp corners every block.
struct SvfLowHigh {
	using value_type = f32; ///< A sample.
	using step_type = f32;  ///< One step per sample.

	/// The cutoff range, fc/fs, and the highest Q.
	static constexpr f32 kLowest = 1.F / 48000.F;
	static constexpr f32 kHighest = 0.49F;
	static constexpr f32 kHighestQ = 50.F;

	/// @brief What the owner sets, once per block.
	struct Settings {
		f32 cutoff = 0.25F;  ///< fc/fs, clamped to [1/48000, 0.49]; NaN takes the lower bound.
		f32 q = 0.70710678F; ///< Q, clamped to [0.5, 50]; NaN takes the lower bound.
	};

	/// @brief This block's k and gains, over V.
	template <class V>
	struct CoefficientsT {
		V k{};  ///< 1/Q.
		V a1{}; ///< 1/(1 + g(g + k)).
		V a2{}; ///< g·a1.
		V a3{}; ///< g·a2.
		// NOLINTNEXTLINE(readability-identifier-naming): `fields` is the name poly_kernel requires.
		static constexpr auto fields =
		    std::tuple{&CoefficientsT::k, &CoefficientsT::a1, &CoefficientsT::a2, &CoefficientsT::a3};
	};
	using Coefficients = CoefficientsT<f32>;

	/// @brief The integrators and the coefficients' current values, over V. StateT{} is silence, fresh.
	template <class V>
	struct StateT {
		V ic1{}; ///< The band-pass integrator.
		V ic2{}; ///< The low-pass integrator.
		V k{};   ///< Ramped.
		V a1{};  ///< Ramped; 0 only when fresh.
		V a2{};  ///< Ramped.
		V a3{};  ///< Ramped.
		// NOLINTNEXTLINE(readability-identifier-naming): `fields` is the name poly_kernel requires.
		static constexpr auto fields =
		    std::tuple{&StateT::ic1, &StateT::ic2, &StateT::k, &StateT::a1, &StateT::a2, &StateT::a3};
	};
	using State = StateT<f32>;

	/// @brief The coefficients' per-sample steps, over V.
	template <class V>
	struct BlockT {
		V k;  ///< Its step.
		V a1; ///< Its step.
		V a2; ///< Its step.
		V a3; ///< Its step.
	};
	using Block = BlockT<f32>;

	/// @brief The targets for @p settings, as fp::Svf computes its coefficients.
	[[nodiscard]] static Coefficients coefficients(const Settings& settings) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		const f32 fc = std::clamp(settings.cutoff >= kLowest ? settings.cutoff : kLowest, kLowest, kHighest);
		const f32 q = std::clamp(settings.q >= 0.5F ? settings.q : 0.5F, 0.5F, kHighestQ);
		const auto g = static_cast<f32>(detail::tan_pi(static_cast<double>(fc)));
		const f32 k = 1.F / q;
		const f32 a1 = 1.F / (1.F + (g * (g + k)));
		const f32 a2 = g * a1;
		return {.k = k, .a1 = a1, .a2 = a2, .a3 = g * a2};
	}

	/// @brief A fresh state takes the targets at once; then each coefficient's step to its target over @p n samples.
	template <class V>
	[[nodiscard]] static BlockT<V> prepare(const CoefficientsT<V>& c, StateT<V>& s, std::size_t n) {
		const auto fresh = s.a1 <= V{0.F};
		s.k = select(fresh, c.k, s.k);
		s.a1 = select(fresh, c.a1, s.a1);
		s.a2 = select(fresh, c.a2, s.a2);
		s.a3 = select(fresh, c.a3, s.a3);
		const f32 inv_n = ramp_inverse(n);
		return {.k = ramp_step(c.k, s.k, inv_n),
		        .a1 = ramp_step(c.a1, s.a1, inv_n),
		        .a2 = ramp_step(c.a2, s.a2, inv_n),
		        .a3 = ramp_step(c.a3, s.a3, inv_n)};
	}

	/// @brief One sample over V: {low-pass, high-pass}.
	template <class V>
	[[nodiscard]] [[gnu::always_inline]] static StereoOf<V> step(const CoefficientsT<V>& /*c*/, const BlockT<V>& b,
	                                                             StateT<V>& s, std::type_identity_t<V> x) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		const V k = ramp_next(s.k, b.k);
		const V a1 = ramp_next(s.a1, b.a1);
		const V a2 = ramp_next(s.a2, b.a2);
		const V a3 = ramp_next(s.a3, b.a3);
		V v2{};
		const V v1 = svf_tick(a1, a2, a3, s.ic1, s.ic2, x, v2);
		return {.left = v2, .right = (x - (k * v1)) - v2};
	}
};

static_assert(processor_kernel<SvfLowHigh> && stereo_output_kernel<SvfLowHigh>);

} // namespace deluge::dsp::fp
