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
#include "dsp/float/math/countdown.h"
#include "dsp/float/math/param_ramp.h"
#include "dsp/float/math/sine.h"
#include "dsp/float/osc/saw_bands.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <tuple>
#include <type_traits>

/// @file
/// @brief fp::TzfmOscillator: a sine or band-limited saw with a through-zero linear-FM input.
namespace deluge::dsp::fp {

/// @brief A sine or saw whose phase accumulates its input: the layered drum's carrier. A processor; its input m is the
/// modulator, held to ±1.
/// @details Per sample: `read = wrap(phase + depth·m)`, `out = wave(read)`, `phase = wrap(read + f0)`.
/// The modulation is added to the phase itself, not just to the read, so it accumulates: true FM, the instantaneous
/// frequency f0 + depth·m. **Through zero:** where that is negative the phase runs backwards, wrapping in [0, 1) either
/// way. Depth is limited once per block (in `coefficients`) so that f0 + depth stays in [0, 0.5): at
/// m = +1 the instantaneous frequency stays below Nyquist. f0 − depth is held below 0.5 too, so at
/// m = −1 a negative depth can't pass Nyquist either; there the frequency f0 − depth may run from f0 down through zero
/// to −0.5.
///
/// SINE reads @ref sine_unit_nowrap. SAW reads @ref saw_bands falling (the layered drum's ramp falls), its band chosen
/// each sample from |f0 + depth·m|: a band-limited table read backwards is as band-limited as read forwards. Call
/// build_saw_bands() once before rendering SAW.
///
/// Frequency and depth ramp linearly across each block (fp::ParamRamp); a fresh or parked lane starts them at their
/// targets. The event @ref restart zeroes the phase on a given sample (the layered drum restarts the phase on a source
/// change).
struct TzfmOscillator {
	using value_type = f32; ///< A sample, within ±1 (a saw band's Gibbs overshoot rides above).
	using step_type = f32;  ///< One step per sample.

	/// @brief The waveform.
	enum class Mode : uint8_t {
		SINE, ///< A sine.
		SAW,  ///< A falling band-limited saw.
	};
	using Modes = ModeList<Mode::SINE, Mode::SAW>;

	/// The highest frequency, and the bound on frequency + depth: just below Nyquist.
	static constexpr f32 kHighest = 0.4999F;

	/// @brief What the owner sets, once per block.
	struct Settings {
		f32 frequency = 0.01F;  ///< f0/fs, [0, kHighest]; NaN takes 0.
		f32 depth = 0.F;        ///< Cycles per sample per unit m, held so f0 + depth is in [0, kHighest]; NaN takes 0.
		Mode mode = Mode::SINE; ///< The waveform.
	};

	/// @brief The block's targets, over V.
	template <class V>
	struct CoefficientsT {
		V frequency{}; ///< f0's target.
		V depth{};     ///< The depth's target.
		Mode mode = Mode::SINE;
		// NOLINTNEXTLINE(readability-identifier-naming): `fields` is the name poly_kernel requires.
		static constexpr auto fields = std::tuple{&CoefficientsT::frequency, &CoefficientsT::depth};
	};
	using Coefficients = CoefficientsT<f32>;

	/// @brief The phase, the ramps' values and a pending reset, over V. StateT{} starts a cycle at its targets.
	template <class V>
	struct StateT {
		V phase{};               ///< In [0, 1).
		V frequency{};           ///< f0, ramping.
		V depth{};               ///< The depth, ramping.
		V started{};             ///< 0 until the first block, which starts the ramps at their targets.
		V reset{kCountdownIdle}; ///< A pending reset's countdown.
		// NOLINTNEXTLINE(readability-identifier-naming): `fields` is the name poly_kernel requires.
		static constexpr auto fields =
		    std::tuple{&StateT::phase, &StateT::frequency, &StateT::depth, &StateT::started, &StateT::reset};
	};
	using State = StateT<f32>;

	/// @brief The ramps' per-sample steps, over V.
	template <class V>
	struct BlockT {
		V frequency; ///< f0's step.
		V depth;     ///< The depth's step.
	};
	using Block = BlockT<f32>;

	/// @brief The clamped frequency and the depth limited: shifted so f0 + depth is in
	/// [0, kHighest].
	[[nodiscard]] static Coefficients coefficients(const Settings& settings) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		const f32 f = settings.frequency >= 0.F ? std::min(settings.frequency, kHighest) : 0.F;
		const f32 depth = settings.depth == settings.depth ? settings.depth : 0.F;
		// f0 + depth in [0, kHighest] (m = +1), and f0 − depth no more than kHighest (m = −1), so a
		// negative depth can't take the instantaneous frequency past Nyquist either. In the voicing's range the second
		// never binds.
		return {.frequency = f,
		        .depth = std::clamp(depth, std::max(0.F - f, f - kHighest), kHighest - f),
		        .mode = settings.mode};
	}

	/// @brief The ramps' steps for a block of @p n samples. The first block starts them at their targets.
	template <class V>
	[[nodiscard]] static BlockT<V> prepare(const CoefficientsT<V>& c, StateT<V>& s, std::size_t n) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		const auto fresh = s.started < V{0.5F};
		s.frequency = select(fresh, c.frequency, s.frequency);
		s.depth = select(fresh, c.depth, s.depth);
		s.started = V{1.F};
		const f32 inv_n = ramp_inverse(n);
		return {.frequency = ramp_step(c.frequency, s.frequency, inv_n), .depth = ramp_step(c.depth, s.depth, inv_n)};
	}

	/// @brief Zeroes the phase @p offset samples into the next block (later ones carry over, up to 2^24). Of this and a
	/// pending one, the earlier is kept (fp::Countdown).
	static void restart(const Coefficients& /*c*/, State& s, uint32_t offset) { Countdown<f32>::arm(s.reset, offset); }

	/// @brief One sample over V: the modulator @p m.
	template <Mode M, class V>
	[[nodiscard]] [[gnu::always_inline]] static V step(const CoefficientsT<V>& /*c*/, const BlockT<V>& b, StateT<V>& s,
	                                                   std::type_identity_t<V> m) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		const V zero{0.F};
		const V one{1.F};
		const V f = ramp_next(s.frequency, b.frequency);
		const V depth = ramp_next(s.depth, b.depth);
		const V phase = select(Countdown<V>::fires(s.reset), zero, s.phase);
		// m held to ±1 (NaN takes −1), so |depth·m| < 0.5 and one wrap either side suffices.
		const V dm = depth * min(select(m >= V{-1.F}, m, V{-1.F}), one);
		const V read = wrap(phase + dm);
		s.phase = wrap(read + f);
		if constexpr (M == Mode::SINE) {
			return sine_unit_nowrap(read);
		}
		else {
			const V inst = abs(f + dm);
			// The richest band that cannot alias: band b holds 2^(10 − b) harmonics; count the tops that would.
			V band = zero;
			for (std::size_t j = 1; j < kSawBands; ++j) {
				band = band + select(inst * V{static_cast<f32>(std::size_t{1} << j)} >= V{0.5F}, one, zero);
			}
			// The band's size and first sample (bands thin as they lose harmonics), read as TableOscillator reads them
			const V size = gather(kBandSizes.data(), band);
			const V position = read * size;
			const V whole = trunc_nonnegative(position);
			const V frac = position - whole;
			const V index = gather(kBandOffsets.data(), band) + whole;
			const f32* table = saw_bands();
			const V a = gather(table, index);
			const V c = gather(table, index + one);
			return zero - mul_add(a, frac, c - a);
		}
	}

private:
	/// Each band's samples per cycle, as f32 (@ref band_size).
	static constexpr std::array<f32, kSawBands> kBandSizes = [] {
		std::array<f32, kSawBands> sizes{};
		for (std::size_t b = 0; b < kSawBands; ++b) {
			sizes[b] = static_cast<f32>(band_size(b));
		}
		return sizes;
	}();
	/// Each band's first sample's index in saw_bands(), as f32 (@ref band_offset).
	static constexpr std::array<f32, kSawBands> kBandOffsets = [] {
		std::array<f32, kSawBands> offsets{};
		for (std::size_t b = 0; b < kSawBands; ++b) {
			offsets[b] = static_cast<f32>(band_offset(b));
		}
		return offsets;
	}();

	/// @p x in (−1, 2) wrapped into [0, 1).
	template <class V>
	[[nodiscard]] [[gnu::always_inline]] static V wrap(V x) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		x = select(x < V{0.F}, x + V{1.F}, x);
		return select(x >= V{1.F}, x - V{1.F}, x);
	}
};

static_assert(processor_kernel<TzfmOscillator>);

} // namespace deluge::dsp::fp
