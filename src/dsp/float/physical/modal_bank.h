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

#include <algorithm>
#include <array>
#include <cstddef>
#include <tuple>
#include <type_traits>

/// @file
/// @brief fp::ModalBank<M>: M resonant modes per copy, each a band-pass SVF with its own left and right gain, in float,
/// written once over its value type.
namespace deluge::dsp::fp {

/// @brief M modes per copy: each a band-pass section of fp::Svf's topology at its own frequency and Q, its output
/// added into left and right through its own gains, in mode order. A processor with a stereo output.
/// @details Heavily based on Mutable Instruments' code, copyright 2015 Emilie Gillet (MI's modal resonator.cc) and 2016
/// (MI's macro-oscillator resonator.cc) (MIT License): a bank of band-pass modes excited by one input. The modes are
/// ours (fp::Svf's trapezoidal section, through @ref svf_tick); MI's odd/even outputs are one setting of the per-mode
/// gains, which the voicing layer computes.
///
/// **Placements.** `Mono<ModalBank<64>>` is one 64-mode resonator; `Poly<ModalBank<64>, 4>` four, one per lane (lanes
/// as voices); `Bank<ModalBank<16>, 4, mix::Sum>` one 64-mode resonator whose mode i sits in lane i mod 4 (lanes as
/// modes). Each lane equals the scalar copy bit for bit.
///
/// **Per block.** `coefficients` only clamps and stores each mode's frequency, Q and gain targets. `prepare` derives
/// the SVF terms lane-wide, g = fast_tan_pi(f), k = 1/q, a1 = 1/(1 + g(g + k)), a2 = g·a1, a3 = g·a2 (the reciprocals
/// NEON's estimate refined), for the modes below the lanes' highest active count, which bounds the block's mode loop. A
/// mode at or past a lane's own active count is at rest in that lane: its integrators and gains are zeroed every block,
/// so a mode that comes back starts silent. Changing a mode's frequency or Q keeps its integrators, as fp::Svf does.
///
/// **Gains ramp** per sample from the last block's value to the new target, linearly, landing on the target at the
/// block's last sample (to rounding); a block of 0 samples moves nothing. A mode at rest (both integrators zero: fresh,
/// reset, or silent) takes its target at once, since gain · 0 cannot click.
template <std::size_t M>
requires(M > 0)
struct ModalBank {
	using value_type = f32; ///< A sample.
	using step_type = f32;  ///< One step per sample.

	/// The lowest and highest mode frequency, as fractions of the sample rate.
	static constexpr f32 kLowest = 1.f / 48000.f;
	static constexpr f32 kHighest = 0.49f;
	/// The highest Q: MI's resonator voicing reaches millions on its top modes at full damping.
	static constexpr f32 kHighestQ = 1e7f;

	/// @brief One mode's physical settings.
	struct ModeSettings {
		f32 frequency = 0.01f; ///< f/fs, clamped to [1/48000, 0.49]; NaN takes the lower bound.
		f32 q = 10.f;          ///< Clamped to [0.5, 1e7]; NaN takes 0.5.
		f32 gain_left = 0.f;   ///< Clamped to [−4, 4]; NaN takes 0.
		f32 gain_right = 0.f;  ///< Clamped to [−4, 4]; NaN takes 0.
	};

	/// @brief What the owner sets, once per block from the voicing layer.
	struct Settings {
		std::array<ModeSettings, M> modes{}; ///< Mode i's settings.
		std::size_t active = M;              ///< The modes that sound, 0 … M: modes 0 … active − 1.
	};

	/// @brief Each mode's clamped settings and the active count, over V.
	template <class V>
	struct CoefficientsT {
		std::array<V, M> frequency{};    ///< f/fs.
		std::array<V, M> q{};            ///< Q.
		std::array<V, M> target_left{};  ///< The left gain this block ramps to.
		std::array<V, M> target_right{}; ///< The right gain this block ramps to.
		V active{};                      ///< The active mode count, an integer held in a float.
		// NOLINTNEXTLINE(readability-identifier-naming): `fields` is the name poly_kernel requires.
		static constexpr auto fields =
		    std::tuple{&CoefficientsT::frequency, &CoefficientsT::q, &CoefficientsT::target_left,
		               &CoefficientsT::target_right, &CoefficientsT::active};
	};
	using Coefficients = CoefficientsT<f32>;

	/// @brief Each mode's integrators and current gains, over V. StateT{} is silence.
	template <class V>
	struct StateT {
		std::array<V, M> ic1{};        ///< The band-pass integrators.
		std::array<V, M> ic2{};        ///< The low-pass integrators.
		std::array<V, M> gain_left{};  ///< The left gains, ramping.
		std::array<V, M> gain_right{}; ///< The right gains, ramping.
		// NOLINTNEXTLINE(readability-identifier-naming): `fields` is the name poly_kernel requires.
		static constexpr auto fields = std::tuple{&StateT::ic1, &StateT::ic2, &StateT::gain_left, &StateT::gain_right};
	};
	using State = StateT<f32>;

	/// @brief The block's SVF terms and gain steps, over V, and the mode loop's bound.
	template <class V>
	struct BlockT {
		std::array<V, M> a1;         ///< 1/(1 + g(g + k)).
		std::array<V, M> a2;         ///< g·a1.
		std::array<V, M> a3;         ///< g·a2.
		std::array<V, M> step_left;  ///< The left gain's per-sample step.
		std::array<V, M> step_right; ///< The right gain's per-sample step.
		std::size_t bound;           ///< The modes stepped: the lanes' highest active count.
	};
	using Block = BlockT<f32>;

	/// @brief The clamped settings.
	[[nodiscard]] static Coefficients coefficients(const Settings& settings) {
		Coefficients c{};
		for (std::size_t i = 0; i < M; ++i) {
			const ModeSettings& m = settings.modes[i];
			// Each comparison fails on NaN, which so takes the lower bound (0 for a gain).
			c.frequency[i] = std::min(m.frequency >= kLowest ? m.frequency : kLowest, kHighest);
			c.q[i] = std::min(m.q >= 0.5f ? m.q : 0.5f, kHighestQ);
			c.target_left[i] = clamp_gain(m.gain_left);
			c.target_right[i] = clamp_gain(m.gain_right);
		}
		c.active = static_cast<f32>(std::min(settings.active, M));
		return c;
	}

	/// @brief The block's SVF terms and gain steps for @p n samples; rests the modes past each lane's active count.
	template <class V>
	[[nodiscard]] static BlockT<V> prepare(const CoefficientsT<V>& c, StateT<V>& s, std::size_t n) {
		BlockT<V> b;
		prepare_into(c, s, n, b);
		return b;
	}

	/// @brief @ref prepare, written into @p b where the wrapper keeps it (Poly and Bank keep a large Block as member
	/// scratch, not on the stack). The modes from the bound up are left as they were: the step never reads them.
	template <class V>
	static void prepare_into(const CoefficientsT<V>& c, StateT<V>& s, std::size_t n, BlockT<V>& b) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		b.bound = static_cast<std::size_t>(max_lane(c.active));
		const V per_sample{n == 0 ? 0.f : 1.f / static_cast<f32>(n)};
		const V zero{0.f};
		const V one{1.f};
		for (std::size_t i = 0; i < M; ++i) {
			const auto in_use = V{static_cast<f32>(i)} < c.active;
			s.ic1[i] = select(in_use, s.ic1[i], zero);
			s.ic2[i] = select(in_use, s.ic2[i], zero);
			// A mode at rest (both integrators zero) outputs gain · 0, so it takes its target gain at once, without a
			// ramp: an impulse into a fresh or reset bank is heard whole, and nothing clicks.
			const auto still = select(abs(s.ic1[i]) <= zero, abs(s.ic2[i]), one) <= zero;
			s.gain_left[i] = select(in_use, select(still, c.target_left[i], s.gain_left[i]), zero);
			s.gain_right[i] = select(in_use, select(still, c.target_right[i], s.gain_right[i]), zero);
			if (i < b.bound) {
				const V g = detail::fast_tan_pi(c.frequency[i]);
				const V k = reciprocal(c.q[i]);
				const V a1 = reciprocal(V{1.f} + (g * (g + k)));
				const V a2 = g * a1;
				// A mode out of use in a lane still ticks there (the loop runs to the busiest lane's count): with all
				// three terms zero its integrators stay at the zero prepare gave them, so nothing stale comes back
				// when the lane's count regrows.
				b.a1[i] = select(in_use, a1, zero);
				b.a2[i] = select(in_use, a2, zero);
				b.a3[i] = select(in_use, g * a2, zero);
				b.step_left[i] = select(in_use, (c.target_left[i] - s.gain_left[i]) * per_sample, zero);
				b.step_right[i] = select(in_use, (c.target_right[i] - s.gain_right[i]) * per_sample, zero);
			}
		}
	}

	/// @brief One sample over V: every mode below the bound ticks, its gains move one step, and its band-pass adds
	/// into left and right, mode by mode.
	template <class V>
	[[nodiscard]] [[gnu::always_inline]] static StereoOf<V> step(const CoefficientsT<V>& /*c*/, const BlockT<V>& b,
	                                                             StateT<V>& s, std::type_identity_t<V> x) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		V left{0.f};
		V right{0.f};
		for (std::size_t i = 0; i < b.bound; ++i) {
			V v2{};
			const V bp = svf_tick(b.a1[i], b.a2[i], b.a3[i], s.ic1[i], s.ic2[i], x, v2);
			s.gain_left[i] = s.gain_left[i] + b.step_left[i];
			s.gain_right[i] = s.gain_right[i] + b.step_right[i];
			left = mul_add(left, s.gain_left[i], bp);
			right = mul_add(right, s.gain_right[i], bp);
		}
		return {.left = left, .right = right};
	}

private:
	[[nodiscard]] static f32 clamp_gain(f32 g) {
		// NaN fails both comparisons and takes 0.
		if (g >= -4.f && g <= 4.f) {
			return g;
		}
		if (g > 4.f) {
			return 4.f;
		}
		return g < -4.f ? -4.f : 0.f;
	}
};

} // namespace deluge::dsp::fp
