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
#include <numbers>
#include <tuple>
#include <type_traits>

/// @file
/// @brief fp::LowPassGate: MI's low-pass gate, a VCA and a low-pass both opened by a vactrol, per sample, in float,
/// written once over its value type.
namespace deluge::dsp::fp {

/// @brief The audio times the vactrol state s, through a low-pass whose cutoff opens with s⁴ (and with `colour`),
/// with high frequencies bled past the filter as s falls and `colour` rises. A mixer: its inputs are the audio and s
/// (from an fp::Vactrol), s clamped to [0, 1] (NaN taking 0) and the audio to ±16 (NaN taking 0).
/// @details Heavily based on Mutable Instruments' code, copyright 2016 Emilie Gillet (MIT License): MI's
/// LowPassGate and the coefficient side of its LPGEnvelope, which MI computes once per 12-sample block; here per
/// sample. Gain s; cutoff f = 0.003 + 0.3·s⁴ + 0.04·colour; stmlib's Svf low-pass at Q 0.4 with its FREQUENCY_DIRTY
/// tangent g = f·(π + 0.3736·π³·f²) and h = 1/(1 + g/0.4 + g²) by @ref reciprocal; out = lp + (x·s − lp)·bleed with
/// bleed = (tail² + (1 − tail²)·colour)·colour², tail = 1 − s. `colour` ramps per sample. At s = 0 from rest the
/// output is exactly 0.
struct LowPassGate {
	using value_type = f32; ///< A sample.
	using step_type = f32;  ///< One step per sample.

	/// @brief What the owner sets, once per block.
	struct Settings {
		f32 colour = 0.F; ///< MI's hf: opens the top end, clamped to [0, 1]; NaN takes 0.
	};

	/// @brief The clamped colour, over V.
	template <class V>
	struct CoefficientsT {
		V colour{}; ///< hf.
		// NOLINTNEXTLINE(readability-identifier-naming): `fields` is the name poly_kernel requires.
		static constexpr auto fields = std::tuple{&CoefficientsT::colour};
	};
	using Coefficients = CoefficientsT<f32>;

	/// @brief The filter's two states and the ramped colour, over V. StateT{} is silence.
	template <class V>
	struct StateT {
		V state_1{}; ///< The band-pass integrator.
		V state_2{}; ///< The low-pass integrator.
		V colour{};  ///< Ramped.
		// NOLINTNEXTLINE(readability-identifier-naming): `fields` is the name poly_kernel requires.
		static constexpr auto fields = std::tuple{&StateT::state_1, &StateT::state_2, &StateT::colour};
	};
	using State = StateT<f32>;

	/// @brief The colour ramp's per-sample step, over V.
	template <class V>
	struct BlockT {
		V colour; ///< Its step.
	};
	using Block = BlockT<f32>;

	/// @brief The clamped colour.
	[[nodiscard]] static Coefficients coefficients(const Settings& settings) {
		return {.colour = settings.colour >= 0.F ? std::min(settings.colour, 1.F) : 0.F};
	}

	/// @brief The ramp's step to this block's target over @p n samples.
	template <class V>
	[[nodiscard]] static BlockT<V> prepare(const CoefficientsT<V>& c, StateT<V>& s, std::size_t n) {
		return {.colour = ramp_step(c.colour, s.colour, ramp_inverse(n))};
	}

	/// @brief One sample over V: the audio @p x_in through the gate opened to @p s_in.
	template <class V>
	[[nodiscard]] [[gnu::always_inline]] static V step(const CoefficientsT<V>& /*c*/, const BlockT<V>& b, StateT<V>& st,
	                                                   std::type_identity_t<V> x_in, std::type_identity_t<V> s_in) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		constexpr f32 kPi = std::numbers::pi_v<f32>;
		constexpr auto kDirty = static_cast<f32>(3.736e-01 * std::numbers::pi * std::numbers::pi * std::numbers::pi);
		constexpr f32 kR = 1.F / 0.4F;
		const V zero{0.F};
		const V one{1.F};
		const V s = min(select(s_in > zero, s_in, zero), one);
		// −inf and below −16 take −16; NaN fails both comparisons and takes 0, silence rather than a full-scale step.
		const V x = min(select(x_in > V{-16.F}, x_in, select(x_in < V{-15.F}, V{-16.F}, zero)), V{16.F});
		const V hf = ramp_next(st.colour, b.colour);

		const V s_2 = s * s;
		const V s_4 = s_2 * s_2;
		const V f = (V{0.003F} + (V{0.3F} * s_4)) + (hf * V{0.04F});
		const V g = f * (V{kPi} + ((V{kDirty} * f) * f));
		const V h = reciprocal((one + (V{kR} * g)) + (g * g));

		const V in = x * s;
		const V hp = (((in - (V{kR} * st.state_1)) - (g * st.state_1)) - st.state_2) * h;
		const V bp = (g * hp) + st.state_1;
		st.state_1 = (g * hp) + bp;
		const V lp = (g * bp) + st.state_2;
		st.state_2 = (g * bp) + lp;

		const V tail = one - s;
		const V tail_2 = tail * tail;
		const V bleed = ((tail_2 + ((one - tail_2) * hf)) * hf) * hf;
		return lp + ((in - lp) * bleed);
	}
};

static_assert(mixer_kernel<LowPassGate>);

} // namespace deluge::dsp::fp
