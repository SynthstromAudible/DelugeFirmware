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
#include "dsp/core/mode.h"
#include "dsp/core/pack_f32.h"
#include "dsp/core/sample.h"
#include "dsp/core/sample_lanes.h"
#include "dsp/float/math/detail.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <tuple>
#include <type_traits>

/// @file
/// @brief fp::Svf: the topology-preserving state-variable filter (Simper/Cytomic), in float, written once over its
/// value type so Poly steps a copy per lane.
namespace deluge::dsp::fp {

/// @brief One sample of the trapezoidal SVF over V, as fp::Svf steps it: v3 = x − ic2; v1 = a1·ic1 + a2·v3;
/// v2 = ic2 + a2·ic1 + a3·v3; ic1 ← 2·v1 − ic1; ic2 ← 2·v2 − ic2. Shared by every kernel built on SVF sections (the
/// modal bank's modes), so that they round as fp::Svf does.
/// @return v1, the band-pass; @p v2_out receives v2, the low-pass.
template <class V>
[[nodiscard]] [[gnu::always_inline]] inline V svf_tick(V a1, V a2, V a3, V& ic1, V& ic2, V x, V& v2_out) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	const V v3 = x - ic2;
	const V v1 = mul_add(a1 * ic1, a2, v3);
	const V v2 = mul_add(mul_add(ic2, a2, ic1), a3, v3);
	ic1 = (v1 + v1) - ic1;
	ic2 = (v2 + v2) - ic2;
	v2_out = v2;
	return v1;
}

/// @brief The trapezoidal SVF: g = tan(π·fc/fs), k = 1/Q, a1 = 1/(1 + g(g + k)), a2 = g·a1, a3 = g·a2.
/// Per sample: v3 = x − ic2; v1 = a1·ic1 + a2·v3; v2 = ic2 + a2·ic1 + a3·v3; ic1 ← 2·v1 − ic1; ic2 ← 2·v2 − ic2.
/// @details LOW_PASS returns v2, BAND_PASS v1, HIGH_PASS x − k·v1 − v2, NOTCH x − k·v1. Every mode moves the state
/// identically, so a mode change between blocks keeps the state. v1 peaks at Q at fc; the other modes at unity.
/// Stable at every setting the clamps allow.
struct Svf {
	using value_type = f32; ///< A sample, normalised to ±1.
	using step_type = f32;  ///< One step per sample.

	/// @brief What a step returns.
	enum class Mode : uint8_t {
		LOW_PASS,  ///< v2.
		BAND_PASS, ///< v1: gain Q at fc (k·v1 is the unity-gain band-pass).
		HIGH_PASS, ///< x − k·v1 − v2.
		NOTCH,     ///< x − k·v1.
	};
	using Modes = ModeList<Mode::LOW_PASS, Mode::BAND_PASS, Mode::HIGH_PASS, Mode::NOTCH>;

	/// @brief What the owner sets.
	template <class V>
	struct SettingsT {
		V cutoff{0.25f};            ///< fc/fs, clamped to [1/48000, 0.49].
		V q{0.70710678f};           ///< Q, clamped to [0.5, 40].
		Mode mode = Mode::LOW_PASS; ///< What a step returns; every lane's.
	};
	using Settings = SettingsT<f32>;

	/// @brief k and the three gains, over V.
	template <class V>
	struct CoefficientsT {
		V k{};                      ///< 1/Q.
		V a1{};                     ///< 1/(1 + g(g + k)).
		V a2{};                     ///< g·a1.
		V a3{};                     ///< g·a2.
		Mode mode = Mode::LOW_PASS; ///< Shared by every lane.
		// NOLINTNEXTLINE(readability-identifier-naming): `fields` is the name poly_kernel requires.
		static constexpr auto fields =
		    std::tuple{&CoefficientsT::k, &CoefficientsT::a1, &CoefficientsT::a2, &CoefficientsT::a3};
	};
	using Coefficients = CoefficientsT<f32>;

	/// @brief The two integrators, over V. StateT{} is silence.
	template <class V>
	struct StateT {
		V ic1{}; ///< The band-pass integrator.
		V ic2{}; ///< The low-pass integrator.
		// NOLINTNEXTLINE(readability-identifier-naming): `fields` is the name poly_kernel requires.
		static constexpr auto fields = std::tuple{&StateT::ic1, &StateT::ic2};
	};
	using State = StateT<f32>;

	/// @brief One filter's coefficients: the f32 lane form (a braced Settings needs no lane type).
	[[nodiscard]] static Coefficients coefficients(const Settings& settings) { return coefficients<f32>(settings); }
	/// @brief The coefficients for @p settings, in each lane of V (f32 or a Pack): tan(π·fc) by detail::fast_tan_pi
	/// (within 4 ulps) and the divisions by dsp::reciprocal; each coefficient within 8 ulps of the double path's, and a
	/// lane takes the scalar's bits, on the host and the A9.
	template <class V>
	[[nodiscard]] static CoefficientsT<V> coefficients(const SettingsT<V>& settings) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		using dsp::min;
		using dsp::select;
		// A NaN cutoff or Q takes its lower bound (a NaN compares false), so tan_pi only ever sees a valid frequency
		constexpr f32 kLowest = 1.f / 48000.f;
		const V fc = min(select(settings.cutoff >= V{kLowest}, settings.cutoff, V{kLowest}), V{0.49f});
		const V q = min(select(settings.q >= V{0.5f}, settings.q, V{0.5f}), V{40.f});
		CoefficientsT<V> c = terms(fc, q);
		c.mode = settings.mode;
		return c;
	}
	/// @brief k and the gains for a clamped @p fc and @p q, in each lane: g = tan(π·fc) (detail::fast_tan_pi), k = 1/q,
	/// a1 = 1/(1 + g(g + k)), a2 = g·a1, a3 = g·a2, the divisions by dsp::reciprocal. Every SVF-shaped float filter
	/// takes its gains here.
	template <class V>
	[[nodiscard]] static CoefficientsT<V> terms(V fc, V q) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		const V g = detail::fast_tan_pi(fc);
		const V k = reciprocal(q);
		const V a1 = reciprocal(V{1.f} + (g * (g + k)));
		const V a2 = g * a1;
		return {.k = k, .a1 = a1, .a2 = a2, .a3 = g * a2};
	}

	/// @brief One sample over V: f32 for one copy, Pack<f32, N> for one per lane.
	template <Mode M, class V>
	[[nodiscard]] [[gnu::always_inline]] static V step(const CoefficientsT<V>& c, const EmptyBlock& /*b*/, StateT<V>& s,
	                                                   std::type_identity_t<V> x) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		V v2{};
		const V v1 = svf_tick(c.a1, c.a2, c.a3, s.ic1, s.ic2, x, v2);
		if constexpr (M == Mode::LOW_PASS) {
			return v2;
		}
		else if constexpr (M == Mode::BAND_PASS) {
			return v1;
		}
		else if constexpr (M == Mode::HIGH_PASS) {
			return (x - (c.k * v1)) - v2;
		}
		else {
			return x - (c.k * v1);
		}
	}

	/// @brief step4's bound (look_ahead_kernel): its outputs no further from the same filter in double (the same float
	/// coefficients) than four exact steps are, plus 2^-18; its state likewise, relative to the state's magnitude where
	/// that is over 1 (near the top cutoff the integrators run to tens). Not 2^-18 against the steps themselves: at
	/// high Q the resonance amplifies the steps' own rounding past that (to 8e-6 at Q 40 on full-scale noise), and the
	/// closed form, rounding less often, is the nearer of the two at every cutoff and Q measured.
	static constexpr f32 kLookAheadBound = 0x1p-18f;

	/// @brief Four samples of one filter in closed form, for coefficients that hold (built by look_ahead, once a
	/// block).
	/// @details The state s = (ic1, ic2) moves by A = [[2a1 − 1, −2a2], [2a2, 1 − 2a3]] and B = (2a2, 2a3); a mode's
	/// output is C·s + D·x. Lane j of a group's output is C·A^j·s plus the taps D, C·B, C·A·B, C·A²·B on its input j,
	/// j − 1, j − 2, j − 3; the state after four is A⁴·s + Σ A^(3−i)·B·x_i. A⁴ is held as A⁴ − I, so its small part
	/// keeps its precision when the poles sit near 1 (a low cutoff), where A⁴ itself would round the filter's decay.
	struct LookAhead {
		Pack<f32, 4> o1{}; ///< Lane j: (C·A^j)₁, the output's weight on ic1.
		Pack<f32, 4> o2{}; ///< Lane j: (C·A^j)₂, on ic2.
		Pack<f32, 4> h0{}; ///< D in every lane.
		Pack<f32, 4> h1{}; ///< C·B: the previous input's tap (lane 0's comes from the last group's state).
		Pack<f32, 4> h2{}; ///< C·A·B.
		Pack<f32, 4> h3{}; ///< C·A²·B.
		f32 e11{}, e12{};  ///< A⁴ − I, first row.
		f32 e21{}, e22{};  ///< A⁴ − I, second row.
		Pack<f32, 4> g1{}; ///< Lane i: (A^(3−i)·B)₁, input i's share of ic1 after the group.
		Pack<f32, 4> g2{}; ///< Lane i: (A^(3−i)·B)₂.
	};

	/// @brief The look-ahead form of mode @p M under @p c, computed in double and rounded once per value.
	template <Mode M>
	[[nodiscard]] static LookAhead look_ahead(const Coefficients& c) {
		using D2 = std::array<double, 2>;
		const auto a1 = static_cast<double>(c.a1);
		const auto a2 = static_cast<double>(c.a2);
		const auto a3 = static_cast<double>(c.a3);
		const auto k = static_cast<double>(c.k);
		const auto times_a = [&](const D2& v) -> D2 { // v·A, a row vector times A
			return {(v[0] * ((2. * a1) - 1.)) + (v[1] * (2. * a2)), (v[0] * (-2. * a2)) + (v[1] * (1. - (2. * a3)))};
		};
		const auto a_times = [&](const D2& v) -> D2 { // A·v, A times a column vector
			return {(((2. * a1) - 1.) * v[0]) + ((-2. * a2) * v[1]), ((2. * a2) * v[0]) + ((1. - (2. * a3)) * v[1])};
		};
		const auto dot = [](const D2& u, const D2& v) { return (u[0] * v[0]) + (u[1] * v[1]); };
		// The mode's output row C and direct gain D (HIGH_PASS and NOTCH from the band-pass with k)
		const D2 lp{a2, 1. - a3};
		const D2 bp{a1, -a2};
		D2 row{};
		double direct = 0.;
		if constexpr (M == Mode::LOW_PASS) {
			row = lp;
			direct = a3;
		}
		else if constexpr (M == Mode::BAND_PASS) {
			row = bp;
			direct = a2;
		}
		else if constexpr (M == Mode::HIGH_PASS) {
			row = {(-k * bp[0]) - lp[0], (-k * bp[1]) - lp[1]};
			direct = 1. - (k * a2) - a3;
		}
		else {
			row = {-k * bp[0], -k * bp[1]};
			direct = 1. - (k * a2);
		}
		const D2 b{2. * a2, 2. * a3};
		std::array<D2, 4> rows{row}; // C·A^j
		std::array<D2, 4> bs{b};     // A^j·B
		for (std::size_t j = 1; j < 4; ++j) {
			rows[j] = times_a(rows[j - 1]);
			bs[j] = a_times(bs[j - 1]);
		}
		// A⁴ − I: A² by its columns, then A⁴ = A²·A²
		const D2 c1 = a_times(a_times(D2{1., 0.}));
		const D2 c2 = a_times(a_times(D2{0., 1.}));
		const D2 a4c1{(c1[0] * c1[0]) + (c2[0] * c1[1]), (c1[1] * c1[0]) + (c2[1] * c1[1])};
		const D2 a4c2{(c1[0] * c2[0]) + (c2[0] * c2[1]), (c1[1] * c2[0]) + (c2[1] * c2[1])};
		const auto f = [](double v) { return static_cast<f32>(v); };
		const auto lanes = [&](auto at) { return Pack<f32, 4>::of(f(at(0)), f(at(1)), f(at(2)), f(at(3))); };
		LookAhead l;
		l.o1 = lanes([&](std::size_t j) { return rows[j][0]; });
		l.o2 = lanes([&](std::size_t j) { return rows[j][1]; });
		l.h0 = Pack<f32, 4>{f(direct)};
		l.h1 = Pack<f32, 4>{f(dot(row, bs[0]))};
		l.h2 = Pack<f32, 4>{f(dot(row, bs[1]))};
		l.h3 = Pack<f32, 4>{f(dot(row, bs[2]))};
		l.e11 = f(a4c1[0] - 1.);
		l.e21 = f(a4c1[1]);
		l.e12 = f(a4c2[0]);
		l.e22 = f(a4c2[1] - 1.);
		l.g1 = lanes([&](std::size_t i) { return bs[3 - i][0]; });
		l.g2 = lanes([&](std::size_t i) { return bs[3 - i][1]; });
		return l;
	}

	/// @brief Four samples @p x through the filter @p l describes, from @p s: their outputs, and @p s four samples on.
	[[nodiscard]] [[gnu::always_inline]] static Pack<f32, 4> step4(const LookAhead& l, State& s, Pack<f32, 4> x) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		using P = Pack<f32, 4>;
		const P y = (((((l.o1 * P{s.ic1}) + (l.o2 * P{s.ic2})) + (l.h0 * x)) + (l.h1 * shift_up<1>(x)))
		             + (l.h2 * shift_up<2>(x)))
		            + (l.h3 * shift_up<3>(x));
		const f32 in1 = sum(l.g1 * x);
		const f32 in2 = sum(l.g2 * x);
		const f32 ic1 = s.ic1 + (((l.e11 * s.ic1) + (l.e12 * s.ic2)) + in1);
		s.ic2 = s.ic2 + (((l.e21 * s.ic1) + (l.e22 * s.ic2)) + in2);
		s.ic1 = ic1;
		return y;
	}
};

static_assert(processor_kernel<Svf>);
static_assert(look_ahead_kernel<Svf>);

} // namespace deluge::dsp::fp
