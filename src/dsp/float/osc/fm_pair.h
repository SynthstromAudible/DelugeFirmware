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
#include "dsp/float/math/sine.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <tuple>

/// @file
/// @brief fp::FmPair: MI's 2-op FM core, a modulator and a carrier sine joined by feedback within one sample, in
/// float, written once over its value type.
namespace deluge::dsp::fp {

/// @brief A modulator sine phase-modulating a carrier sine, with MI's two feedbacks: negative `feedback` bends the
/// modulator's increment by the last output (phase feedback, 0.5·fb²), positive `feedback` phase-modulates the
/// modulator by it (0.25·fb²). The last output is a one-pole (coefficient 0.05) of the carrier. Generator; it outputs
/// the carrier.
/// @details Heavily based on Mutable Instruments' code, copyright 2016 Emilie Gillet (MIT License): MI's
/// fm_engine.cc inner loop, its SinePM read as @ref sine_unit of the phase plus the modulation, and its uint32 phases
/// held as f32 in [0, 1). One kernel, not two sines, because the feedback closes within the sample. The model layer
/// runs it at 4× its output rate into a Decimator, as MI does. Every setting ramps per sample (@ref ramp_next).
struct FmPair {
	using value_type = f32; ///< A sample, within ±1.
	using step_type = f32;  ///< One step per sample.

	/// The frequency range, as fractions of the (running) sample rate.
	static constexpr f32 kLowest = 1e-6F;
	static constexpr f32 kHighest = 0.25F;
	/// The highest modulation amount, in cycles of carrier phase per unit of modulator.
	static constexpr f32 kHighestAmount = 8.F;

	/// @brief What the owner sets, once per block.
	struct Settings {
		f32 carrier_frequency = 0.01F;   ///< f/fs, clamped to [1e-6, 0.25]; NaN takes the lower bound.
		f32 modulator_frequency = 0.01F; ///< f/fs, clamped to [1e-6, 0.25]; NaN takes the lower bound.
		f32 amount = 0.F;                ///< The carrier's phase modulation, clamped to [0, 8]; NaN takes 0.
		f32 feedback = 0.F;              ///< Clamped to [−1, 1]; NaN takes 0.
	};

	/// @brief The clamped settings, over V.
	template <class V>
	struct CoefficientsT {
		V carrier_frequency{};   ///< The carrier's f/fs.
		V modulator_frequency{}; ///< The modulator's f/fs.
		V amount{};              ///< The modulation amount.
		V feedback{};            ///< The feedback.
		// NOLINTNEXTLINE(readability-identifier-naming): `fields` is the name poly_kernel requires.
		static constexpr auto fields =
		    std::tuple{&CoefficientsT::carrier_frequency, &CoefficientsT::modulator_frequency, &CoefficientsT::amount,
		               &CoefficientsT::feedback};
	};
	using Coefficients = CoefficientsT<f32>;

	/// @brief The phases, the last output's one-pole and the ramps' values, over V.
	template <class V>
	struct StateT {
		V carrier_phase{};            ///< In [0, 1).
		V modulator_phase{};          ///< In [0, 1).
		V previous_sample{};          ///< The one-pole of the carrier the feedbacks read.
		V carrier_frequency{0.01F};   ///< The ramped carrier frequency.
		V modulator_frequency{0.01F}; ///< The ramped modulator frequency.
		V amount{};                   ///< The ramped amount.
		V feedback{};                 ///< The ramped feedback.
		// NOLINTNEXTLINE(readability-identifier-naming): `fields` is the name poly_kernel requires.
		static constexpr auto fields =
		    std::tuple{&StateT::carrier_phase,     &StateT::modulator_phase,     &StateT::previous_sample,
		               &StateT::carrier_frequency, &StateT::modulator_frequency, &StateT::amount,
		               &StateT::feedback};
	};
	using State = StateT<f32>;

	/// @brief The ramps' per-sample steps, over V.
	template <class V>
	struct BlockT {
		V carrier_frequency;   ///< Its step.
		V modulator_frequency; ///< Its step.
		V amount;              ///< Its step.
		V feedback;            ///< Its step.
	};
	using Block = BlockT<f32>;

	/// @brief The clamped settings.
	[[nodiscard]] static Coefficients coefficients(const Settings& settings) {
		const f32 feedback = std::isnan(settings.feedback) ? 0.F : std::clamp(settings.feedback, -1.F, 1.F);
		return {.carrier_frequency = clamp(settings.carrier_frequency, kLowest, kHighest),
		        .modulator_frequency = clamp(settings.modulator_frequency, kLowest, kHighest),
		        .amount = clamp(settings.amount, 0.F, kHighestAmount),
		        .feedback = feedback};
	}

	/// @brief The ramps' steps to this block's targets over @p n samples.
	template <class V>
	[[nodiscard]] static BlockT<V> prepare(const CoefficientsT<V>& c, StateT<V>& s, std::size_t n) {
		const f32 inv_n = ramp_inverse(n);
		return {.carrier_frequency = ramp_step(c.carrier_frequency, s.carrier_frequency, inv_n),
		        .modulator_frequency = ramp_step(c.modulator_frequency, s.modulator_frequency, inv_n),
		        .amount = ramp_step(c.amount, s.amount, inv_n),
		        .feedback = ramp_step(c.feedback, s.feedback, inv_n)};
	}

	/// @brief One sample over V: the modulator, then the carrier it modulates, then the feedback's one-pole.
	template <class V>
	[[nodiscard]] [[gnu::always_inline]] static V step(const CoefficientsT<V>& /*c*/, const BlockT<V>& b,
	                                                   StateT<V>& s) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		const V zero{0.F};
		const V one{1.F};
		const V carrier_frequency = ramp_next(s.carrier_frequency, b.carrier_frequency);
		const V modulator_frequency = ramp_next(s.modulator_frequency, b.modulator_frequency);
		const V amount = ramp_next(s.amount, b.amount);
		const V feedback = ramp_next(s.feedback, b.feedback);

		const V phase_feedback = select(feedback < zero, (V{0.5F} * feedback) * feedback, zero);
		V modulator_phase = s.modulator_phase + (modulator_frequency * (one + (s.previous_sample * phase_feedback)));
		modulator_phase = select(modulator_phase >= one, modulator_phase - one, modulator_phase);
		V carrier_phase = s.carrier_phase + carrier_frequency;
		carrier_phase = select(carrier_phase >= one, carrier_phase - one, carrier_phase);

		const V modulator_feedback = select(feedback > zero, (V{0.25F} * feedback) * feedback, zero);
		const V modulator = sine_unit(modulator_phase + (modulator_feedback * s.previous_sample));
		const V carrier = sine_unit(carrier_phase + (amount * modulator));
		s.previous_sample = s.previous_sample + (V{0.05F} * (carrier - s.previous_sample));
		s.modulator_phase = modulator_phase;
		s.carrier_phase = carrier_phase;
		return carrier;
	}

private:
	/// @brief @p x within [@p lo, @p hi], NaN taking @p lo.
	[[nodiscard]] static f32 clamp(f32 x, f32 lo, f32 hi) { return x >= lo ? std::min(x, hi) : lo; }
};

static_assert(generator_kernel<FmPair>);

} // namespace deluge::dsp::fp
