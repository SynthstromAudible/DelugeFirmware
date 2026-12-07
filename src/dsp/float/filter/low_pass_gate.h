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
#include <array>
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
/// output is exactly 0. One lane (Mono) renders through @ref mono_block: everything but the filter's two integrators
/// is taken four samples a pack ahead of them.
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

	/// @brief One sample's coefficients over V, from the audio, the vactrol state and the colour: none depends on the
	/// filter's state, so a block can take them ahead of the filter, four samples a pack.
	template <class V>
	struct Taps {
		V g;     ///< The SVF's tangent.
		V h;     ///< 1/(1 + g/Q + g²).
		V in;    ///< The audio times s.
		V bleed; ///< How much of `in` bypasses the low-pass.
	};

	/// @brief The coefficients for one sample over V (see Taps).
	template <class V>
	[[nodiscard]] [[gnu::always_inline]] static Taps<V> taps(V x_in, V s_in, V hf) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		constexpr f32 kPi = std::numbers::pi_v<f32>;
		constexpr auto kDirty = static_cast<f32>(3.736e-01 * std::numbers::pi * std::numbers::pi * std::numbers::pi);
		const V zero{0.F};
		const V one{1.F};
		const V s = min(select(s_in > zero, s_in, zero), one);
		// −inf and below −16 take −16; NaN fails both comparisons and takes 0, silence rather than a full-scale step.
		const V x = min(select(x_in > V{-16.F}, x_in, select(x_in < V{-15.F}, V{-16.F}, zero)), V{16.F});
		const V s_2 = s * s;
		const V s_4 = s_2 * s_2;
		const V f = (V{0.003F} + (V{0.3F} * s_4)) + (hf * V{0.04F});
		const V g = f * (V{kPi} + ((V{kDirty} * f) * f));
		const V tail = one - s;
		const V tail_2 = tail * tail;
		return {.g = g,
		        .h = reciprocal((one + (V{kR} * g)) + (g * g)),
		        .in = x * s,
		        .bleed = ((tail_2 + ((one - tail_2) * hf)) * hf) * hf};
	}

	/// @brief The filter's sample from its taps: the only part that depends on the sample before.
	template <class V>
	[[nodiscard]] [[gnu::always_inline]] static V filter(const Taps<V>& t, V& state_1, V& state_2) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		const V hp = (((t.in - (V{kR} * state_1)) - (t.g * state_1)) - state_2) * t.h;
		const V bp = (t.g * hp) + state_1;
		state_1 = (t.g * hp) + bp;
		const V lp = (t.g * bp) + state_2;
		state_2 = (t.g * bp) + lp;
		return lp + ((t.in - lp) * t.bleed);
	}

	/// @brief One sample over V: the audio @p x_in through the gate opened to @p s_in.
	template <class V>
	[[nodiscard]] [[gnu::always_inline]] static V step(const CoefficientsT<V>& /*c*/, const BlockT<V>& b, StateT<V>& st,
	                                                   std::type_identity_t<V> x_in, std::type_identity_t<V> s_in) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		const V hf = ramp_next(st.colour, b.colour);
		return filter(taps<V>(x_in, s_in, hf), st.state_1, st.state_2);
	}

	/// @brief One lane's block in two passes (see @ref has_mono_block), bit for bit the loop of step: each chunk's taps
	/// four samples a pack, then the filter alone, the only recurrence. A chunk's inputs are all read before its
	/// outputs are written, so either input may be @p out.
	static void mono_block(const Coefficients& /*c*/, const Block& b, State& st, f32* out, std::ptrdiff_t n,
	                       const f32* x_in, const f32* s_in) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		using P = Pack<f32, 4>;
		constexpr std::ptrdiff_t kChunk = 32;
		// Scratch, left uninitialised: each chunk writes every entry it reads, and zeroing 640 B a block would cost
		// cycles the loop exists to save.
		// NOLINTBEGIN(cppcoreguidelines-pro-type-member-init)
		alignas(16) std::array<f32, kChunk> hf;
		alignas(16) std::array<f32, kChunk> g;
		alignas(16) std::array<f32, kChunk> h;
		alignas(16) std::array<f32, kChunk> in;
		alignas(16) std::array<f32, kChunk> bleed;
		// NOLINTEND(cppcoreguidelines-pro-type-member-init)
		// The state and the ramp's step in locals: through the references the compiler cannot rule out that they alias,
		// and would load and store them every sample.
		f32 state_1 = st.state_1;
		f32 state_2 = st.state_2;
		f32 colour = st.colour;
		const f32 colour_step = b.colour;
		for (std::ptrdiff_t base = 0; base < n; base += kChunk) {
			const std::ptrdiff_t m = std::min(kChunk, n - base);
			// The colour ramps by one add a sample, as step's ramp_next does, so every sample sees the same value.
			for (std::ptrdiff_t i = 0; i < m; ++i) {
				hf[i] = ramp_next(colour, colour_step);
			}
			std::ptrdiff_t i = 0;
			for (; i + 4 <= m; i += 4) {
				const Taps<P> t = taps<P>(P::load(x_in + base + i), P::load(s_in + base + i), P::load(&hf[i]));
				t.g.store(&g[i]);
				t.h.store(&h[i]);
				t.in.store(&in[i]);
				t.bleed.store(&bleed[i]);
			}
			for (; i < m; ++i) {
				const Taps<f32> t = taps<f32>(x_in[base + i], s_in[base + i], hf[i]);
				g[i] = t.g;
				h[i] = t.h;
				in[i] = t.in;
				bleed[i] = t.bleed;
			}
			for (std::ptrdiff_t k = 0; k < m; ++k) {
				out[base + k] =
				    filter(Taps<f32>{.g = g[k], .h = h[k], .in = in[k], .bleed = bleed[k]}, state_1, state_2);
			}
		}
		st.state_1 = state_1;
		st.state_2 = state_2;
		st.colour = colour;
	}

private:
	static constexpr f32 kR = 1.F / 0.4F; ///< 1/Q.
};

static_assert(mixer_kernel<LowPassGate>);

} // namespace deluge::dsp::fp
