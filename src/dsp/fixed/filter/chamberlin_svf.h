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
 *
 * Heavily based on Mutable Instruments' code, copyright 2013 Emilie Gillet (MIT License):
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy of this software and associated
 * documentation files (the "Software"), to deal in the Software without restriction, including without limitation
 * the rights to use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies of the Software, and to
 * permit persons to whom the Software is furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in all copies or substantial portions of
 * the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO
 * THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 * AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT,
 * TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
 * SOFTWARE.
 */

#pragma once

#include "dsp/core/fixed_point.h"
#include "dsp/core/kernel.h"
#include "dsp/core/mode.h"
#include "dsp/core/sample.h"
#include "dsp/core/types.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <numbers>
#include <type_traits>

/// @file
/// @brief ChamberlinSvf: MI's state-variable filter, with clamped integrators and punch, as a processor kernel.
namespace deluge::dsp::fixed {

/// @brief The tap a ChamberlinSvf step returns.
enum class ChamberlinSvfMode : uint8_t {
	LOW,  ///< The low-pass integrator.
	BAND, ///< The band-pass integrator.
	HIGH, ///< The high-pass: notch less low.
};

/// @brief A Chamberlin state-variable filter whose integrators clamp at full scale, with MI's punch: the low-pass
/// state raises the cutoff and the damping as it grows, which bends the 808 bass drum's pitch down as it decays. Q27
/// in and out, so it takes MI's resonator drive (up to 8.4 × full scale); the integrators hold to ±32767/32768.
/// @details Each pass, in MI's order, with s = (low > 1/8 ? low : 1/16) when punch is on:
///
///     f′ = f + s · punch/32 · 48000/fs        damp′ = damp + (s − 1/16)/8
///     notch = x − band · damp′
///     low  ← clamp(low + f′ · band)           high = notch − low
///     band ← clamp(band + f′ · high)
///
/// and the step returns the pass's low, band or high tap. With two passes (MI's hat runs its filters twice per
/// sample on the same input) the step returns the two taps' sum, and the cutoff is the per-pass one: two passes at
/// fs/8 ring near fs/4.
///
/// **Clamp.** MI's code clamps the integrators to keep `f · band` inside int32. On a high or punchy hit it acts for the
/// first tens of steps, and MI voiced it by ear with it, so it stays. It also bounds how far punch moves f.
///
/// **Truncation.** At full precision every product rounds. MI's code floors each product to its 16-bit word, which
/// changes how a resonant ring decays (by 2 to 20 % on MI's drums) and leaves a small limit cycle; truncate_bits 12
/// floors each product, punch's terms and the coefficients themselves to that word, as MI's integer tables and
/// shifts do.
///
/// **Coefficients.** From the formulas MI's tables were generated from: f = 2 sin(π min(fc/fs, 1/8)), and
/// damp = min(2(1 − r^¼), 2, 2/f − f/2) for resonance r in [0, 1). Punch's f term is scaled by 48000/fs, so it moves
/// the cutoff by the same Hz at any rate.
template <int Passes = 1>
struct ChamberlinSvf {
	static_assert(Passes == 1 || Passes == 2, "one pass, or MI's hat's two");

	using value_type = Q<27>; ///< A sample, ±16.
	using step_type = Q<27>;  ///< A sample: one step per sample.

	using Mode = ChamberlinSvfMode;                            ///< The tap a step returns, shared by both pass counts.
	using Modes = ModeList<Mode::LOW, Mode::BAND, Mode::HIGH>; ///< All three share the state.

	/// @brief What the owner sets.
	struct Settings {
		f32 cutoff_hz = 1000.F;    ///< Per pass; held to fs/8.
		f32 resonance = 0.F;       ///< In [0, 1): toward 1, less damping.
		f32 punch = 0.F;           ///< In [0, 1]: MI's punch_ / 256. 0 is off.
		f32 sample_rate = 44100.F; ///< In Hz.
		Mode mode = Mode::LOW;     ///< The tap.
		uint8_t truncate_bits = 0; ///< 0 rounds every product; t floors each to a 2^(t − 27) grid (MI's word: 12).
	};

	/// @brief What a step reads.
	struct Coefficients {
		Q<31> f{};             ///< 2 sin(π fc/fs).
		Q<29> damp{};          ///< Up to 2, and punch adds to it.
		Q<31> punch{};         ///< punch/32 · 48000/fs: the f gained per unit of s. 0 is off.
		Mode mode = Mode::LOW; ///< The tap.
		int truncate_bits = 0; ///< As set, held to 0 to 26.
	};

	/// @brief The integrators. State{} is silence.
	struct State {
		Q<27> low{};  ///< The low-pass integrator, within ±32767/32768.
		Q<27> band{}; ///< The band-pass integrator, within ±32767/32768.
	};

	/// @brief The coefficients for @p s at its sample rate.
	[[nodiscard]] static Coefficients coefficients(const Settings& s) {
		const f32 fc = std::min(s.cutoff_hz / s.sample_rate, 0.125F);
		const f32 f = 2.F * std::sin(std::numbers::pi_v<f32> * std::max(fc, 0.F));
		const f32 r = std::clamp(s.resonance, 0.F, 1.F);
		const f32 damp = std::min({2.F * (1.F - std::sqrt(std::sqrt(r))), 2.F, f > 0.F ? 2.F / f - f * 0.5F : 2.F});
		const f32 punch = std::clamp(s.punch, 0.F, 1.F) / 32.F * (48000.F / s.sample_rate);
		const int t = s.truncate_bits < 27 ? s.truncate_bits : 26;
		Q<31> fq = from_float_round<31>(f);
		Q<29> dq = from_float_round<29>(damp);
		if (t > 0) {
			// MI's coefficients are words too: its tables hold f and damp to 2^-15, rounded down.
			fq = to_grid(fq, t);
			dq = to_grid(dq, t);
		}
		return {.f = fq, .damp = dq, .punch = from_float_round<31>(punch), .mode = s.mode, .truncate_bits = t};
	}

	/// @brief One sample: one or two passes on @p x, returning the tap @p M (summed over the passes).
	template <Mode M>
	[[nodiscard]] [[gnu::always_inline]] static Q<27> step(const Coefficients& c, const EmptyBlock& /*b*/, State& s,
	                                                       Q<27> x) {
		const Q<27> y = pass<M>(c, s, x);
		if constexpr (Passes == 2) {
			return add_sat(y, pass<M>(c, s, x));
		}
		else {
			return y;
		}
	}

private:
	static constexpr Q<27> kRail = q<27>(32767.0 / 32768.0);
	static constexpr Q<27> kPunchFloor = q<27>(1.0 / 16.0);
	static constexpr Q<27> kPunchKnee = q<27>(1.0 / 8.0);

	[[nodiscard]] [[gnu::always_inline]] static Q<27> clamp_rail(Q<27> v) {
		return std::clamp(v, neg_sat(kRail), kRail);
	}

	/// @brief @p v floored to the value grid 2^(t − 27): MI's 16-bit word for t = 12.
	template <int F>
	[[nodiscard]] [[gnu::always_inline]] static Q<F> to_grid(Q<F> v, int t) {
		const int drop = t + (F - 27);
		return scale_shl_wrap(scale_shr_floor(v, drop), drop);
	}

	/// @brief a × b at Q<A + B − 31>: rounded at full precision, floored to the grid when truncating.
	template <int A, int B>
	[[nodiscard]] [[gnu::always_inline]] static Q<A + B - 31> product(Q<A> a, Q<B> b, int t) {
		return t == 0 ? mul_doubling_r_sat(a, b) : to_grid(mul_doubling_sat(a, b), t);
	}

	template <Mode M>
	[[nodiscard]] [[gnu::always_inline]] static Q<27> pass(const Coefficients& c, State& st, Q<27> x) {
		const int t = c.truncate_bits;
		Q<31> f = c.f;
		Q<29> damp = c.damp;
		if (c.punch > Q<31>{}) {
			const Q<27> sig = st.low > kPunchKnee ? st.low : kPunchFloor;
			// |low| < 1, so it is exact at Q31 and Q29.
			// The MI original takes s ≫ 4 before its product: s on a grid 16 times coarser when truncating.
			const Q<27> sig_f = t == 0 ? sig : to_grid(sig, t + 4);
			f = add_sat(f, product(as_wrap<Q<31>>(sig_f), c.punch, t));
			const auto lift = as_wrap<Q<29>>(sub_sat(sig, kPunchFloor));
			damp = add_sat(damp, t == 0 ? scale_shr_round<3>(lift) : to_grid(scale_shr_floor(lift, 3), t));
		}
		// band is within the rail, so band · damp′ (up to 2.2) fits Q29.
		const Q<29> band_damp = product(as_wrap<Q<31>>(st.band), damp, t);
		const Q<27> notch = sub_sat(x, t == 0 ? as_round<Q<27>>(band_damp) : as_floor<Q<27>>(band_damp));
		st.low = clamp_rail(add_sat(st.low, product(st.band, f, t)));
		const Q<27> high = sub_sat(notch, st.low);
		st.band = clamp_rail(add_sat(st.band, product(high, f, t)));
		if constexpr (M == Mode::LOW) {
			return st.low;
		}
		else if constexpr (M == Mode::BAND) {
			return st.band;
		}
		else {
			return high;
		}
	}
};

static_assert(processor_kernel<ChamberlinSvf<1>>);
static_assert(processor_kernel<ChamberlinSvf<2>>);
static_assert(!std::is_polymorphic_v<ChamberlinSvf<1>>);

} // namespace deluge::dsp::fixed
