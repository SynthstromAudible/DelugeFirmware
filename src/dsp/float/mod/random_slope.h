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
#include "dsp/float/math/countdown.h"
#include "dsp/float/math/detail.h"
#include "dsp/float/math/param_ramp.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <tuple>
#include <type_traits>

/// @file
/// @brief fp::RandomSlope: the layered drum's random modulator, a ramp between random targets that jumps mid-ramp.
namespace deluge::dsp::fp {

/// @brief A ramp from one random target to the next, taking a new target half way. A processor whose input is uniform
/// noise from its owner, one fresh value per sample (Poly has no Context to draw it).
/// @details Its phase runs over [−1, 1) at 2·rate per sample. Per sample:
/// `out = prev + (next − prev)·(phase + 1)/2`; then the phase advances, and where it crossed 0 upward this sample
/// `prev = next` and `next = input`. The new target lands mid-ramp, so the output jumps there, and again where the
/// phase wraps from 1 to −1 (the ramp, at the new target, restarts from prev, the target before it): the
/// random slopes, two jumps a cycle. Its output stays within the range of its input. The rate ramps linearly across
/// each block (fp::ParamRamp); a fresh or parked lane starts at its target. The event @ref trigger puts the phase at 0
/// on a given sample: the ramp restarts half way.
struct RandomSlope {
	using value_type = f32; ///< The modulation, within the input's range.
	using step_type = f32;  ///< One step per sample.

	/// The highest rate: just below Nyquist.
	static constexpr f32 kHighest = 0.4999F;

	/// @brief What the owner sets, once per block.
	struct Settings {
		f32 rate = 0.001F; ///< Cycles per sample, [0, kHighest]; NaN takes 0.
	};

	/// @brief The block's target, over V.
	template <class V>
	struct CoefficientsT {
		V rate{}; ///< The rate's target.
		// NOLINTNEXTLINE(readability-identifier-naming): `fields` is the name poly_kernel requires.
		static constexpr auto fields = std::tuple{&CoefficientsT::rate};
	};
	using Coefficients = CoefficientsT<f32>;

	/// @brief The phase, the two targets, the rate's ramp and a pending trigger, over V. StateT{} holds 0.
	template <class V>
	struct StateT {
		V phase{};                 ///< In [−1, 1).
		V prev{};                  ///< The target the ramp leaves.
		V next{};                  ///< The target the ramp heads for.
		V rate{};                  ///< The rate, ramping.
		V started{};               ///< 0 until the first block, which starts the ramp at its target.
		V trigger{kCountdownIdle}; ///< A pending trigger's countdown.
		// NOLINTNEXTLINE(readability-identifier-naming): `fields` is the name poly_kernel requires.
		static constexpr auto fields =
		    std::tuple{&StateT::phase, &StateT::prev, &StateT::next, &StateT::rate, &StateT::started, &StateT::trigger};
	};
	using State = StateT<f32>;

	/// @brief The rate's per-sample step, over V.
	template <class V>
	struct BlockT {
		V rate; ///< The rate's step.
	};
	using Block = BlockT<f32>;

	/// @brief The clamped rate.
	[[nodiscard]] static Coefficients coefficients(const Settings& settings) {
		return {.rate = settings.rate >= 0.F ? std::min(settings.rate, kHighest) : 0.F};
	}

	/// @brief The rate's step for a block of @p n samples. The first block starts it at its target.
	template <class V>
	[[nodiscard]] static BlockT<V> prepare(const CoefficientsT<V>& c, StateT<V>& s, std::size_t n) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		s.rate = select(s.started < V{0.5F}, c.rate, s.rate);
		s.started = V{1.F};
		return {.rate = ramp_step(c.rate, s.rate, ramp_inverse(n))};
	}

	/// @brief Puts the phase at 0, mid-ramp, @p offset samples into the next block (later ones carry over, up to
	/// 2^24). Of this and a pending one, the earlier is kept (fp::Countdown).
	static void trigger(const Coefficients& /*c*/, State& s, uint32_t offset) {
		Countdown<f32>::arm(s.trigger, offset);
	}

	/// @brief One sample over V: the noise @p x, taken as the next target where the phase crosses 0.
	template <class V>
	[[nodiscard]] [[gnu::always_inline]] static V step(const CoefficientsT<V>& /*c*/, const BlockT<V>& b, StateT<V>& s,
	                                                   std::type_identity_t<V> x) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		const V zero{0.F};
		const V one{1.F};
		const V rate = ramp_next(s.rate, b.rate);
		const V phase = select(Countdown<V>::fires(s.trigger), zero, s.phase);
		const V out = (((s.next - s.prev) * V{0.5F}) * (phase + one)) + s.prev;
		V advanced = phase + (rate + rate);
		const auto crossed = select(phase < zero, advanced, V{-1.F}) >= zero;
		advanced = select(advanced >= one, advanced - V{2.F}, advanced);
		s.phase = advanced;
		s.prev = select(crossed, s.next, s.prev);
		s.next = select(crossed, detail::finite_or_zero(x), s.next);
		return out;
	}
};

static_assert(processor_kernel<RandomSlope>);

} // namespace deluge::dsp::fp
