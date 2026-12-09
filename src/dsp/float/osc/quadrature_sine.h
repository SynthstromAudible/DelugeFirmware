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
#include "dsp/float/math/param_ramp.h"

#include <algorithm>
#include <concepts>
#include <cstddef>
#include <numbers>
#include <tuple>

/// @file
/// @brief fp::QuadratureSine: MI's magic-circle sine and cosine, in float, written once over its value type.
namespace deluge::dsp::fp {

/// @brief A sine and its quadrature by the magic-circle recurrence x ← x + ε·y, y ← y − ε·x. Generator; its stereo
/// output is {x, y}.
/// @details Heavily based on Mutable Instruments' code, copyright 2016 Emilie Gillet (MIT License): MI's
/// FastSineOscillator, ε its Fast2Sin(f) (a cubic in πf standing in for 2·sin(πf), within 7.3 cents from 16 Hz to
/// 16 kHz at 48 kHz), ramped per sample. The recurrence conserves Q = x² + y² + ε·x·y rather than x² + y², and
/// rounding drifts Q slowly, so `prepare` scales the state by @ref rsqrt(Q) where Q has left (0.5, 2). MI checks
/// x² + y² instead, which at high frequencies (ε near 1.4) leaves that range on a healthy orbit and is rescaled every
/// block; Q only leaves it by drift. A state with no usable Q (zero or not finite) restarts at (1, 0). The amplitude
/// MI folds in is a gain, left to the model layer.
struct QuadratureSine {
	using value_type = f32; ///< A sample, within about ±1.
	using step_type = f32;  ///< One step per sample.

	/// @brief What the owner sets, once per block.
	struct Settings {
		f32 frequency = 0.01F; ///< f/fs, clamped to [1e-6, 0.25]; NaN takes the lower bound.
	};

	/// @brief The recurrence's ε for this block's frequency, over V.
	template <class V>
	struct CoefficientsT {
		V epsilon{}; ///< Fast2Sin(f).
		// NOLINTNEXTLINE(readability-identifier-naming): `fields` is the name poly_kernel requires.
		static constexpr auto fields = std::tuple{&CoefficientsT::epsilon};
	};
	using Coefficients = CoefficientsT<f32>;

	/// @brief The circle's point and the ramped ε, over V. StateT{} starts at (1, 0) with ε 0, as MI's Init.
	template <class V>
	struct StateT {
		V x{1.F};    ///< The cosine-like output.
		V y{};       ///< The sine-like output, a quarter period behind.
		V epsilon{}; ///< The ramped ε.
		// NOLINTNEXTLINE(readability-identifier-naming): `fields` is the name poly_kernel requires.
		static constexpr auto fields = std::tuple{&StateT::x, &StateT::y, &StateT::epsilon};
	};
	using State = StateT<f32>;

	/// @brief The ε ramp's per-sample step, over V.
	template <class V>
	struct BlockT {
		V epsilon; ///< Its step.
	};
	using Block = BlockT<f32>;

	/// @brief MI's Fast2Sin of the clamped frequency.
	[[nodiscard]] static Coefficients coefficients(const Settings& settings) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		const f32 f = settings.frequency >= 1e-6F ? std::min(settings.frequency, 0.25F) : 1e-6F;
		const f32 f_pi = f * std::numbers::pi_v<f32>;
		return {.epsilon = f_pi * (2.F - (((2.F * 0.96F) / 6.F) * f_pi) * f_pi)};
	}

	/// @brief Renormalises a drifted state (Q outside (0.5, 2)), then the ε ramp's step to this block's target over @p
	/// n samples.
	template <class V>
	[[nodiscard]] static BlockT<V> prepare(const CoefficientsT<V>& c, StateT<V>& s, std::size_t n) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		const V norm = ((s.x * s.x) + (s.y * s.y)) + ((s.epsilon * s.x) * s.y);
		const auto on_circle = both(norm > V{0.5F}, norm < V{2.F});
		const auto usable = both(norm > V{1e-30F}, norm < V{1e30F});
		const V scale = rsqrt(select(usable, norm, V{1.F}));
		s.x = select(on_circle, s.x, select(usable, s.x * scale, V{1.F}));
		s.y = select(on_circle, s.y, select(usable, s.y * scale, V{0.F}));
		return {.epsilon = ramp_step(c.epsilon, s.epsilon, ramp_inverse(n))};
	}

	/// @brief One sample over V: {x, y} after the step.
	template <class V>
	[[nodiscard]] [[gnu::always_inline]] static StereoOf<V> step(const CoefficientsT<V>& /*c*/, const BlockT<V>& b,
	                                                             StateT<V>& s) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		const V e = ramp_next(s.epsilon, b.epsilon);
		s.x = s.x + (e * s.y);
		s.y = s.y - (e * s.x);
		return {.left = s.x, .right = s.y};
	}

private:
	/// @brief Both of two per-lane conditions.
	template <class M>
	[[nodiscard]] static M both(M a, M b) {
		if constexpr (std::same_as<M, bool>) {
			return a && b;
		}
		else {
			return a & b;
		}
	}
};

static_assert(generator_kernel<QuadratureSine> && stereo_output_kernel<QuadratureSine>);

} // namespace deluge::dsp::fp
