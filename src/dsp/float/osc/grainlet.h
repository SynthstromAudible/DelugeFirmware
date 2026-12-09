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
#include "dsp/float/math/events.h"
#include "dsp/float/math/param_ramp.h"
#include "dsp/float/math/sine.h"
#include "dsp/float/osc/reset_blep.h"

#include <algorithm>
#include <cstddef>
#include <tuple>

/// @file
/// @brief fp::Grainlet: MI's grainlet oscillator, a formant sine windowed by a shaped carrier and reset on the
/// carrier's phase, in float, written once over its value type.
namespace deluge::dsp::fp {

/// @brief A formant sine at `formant_frequency`, windowed by a carrier of `carrier_shape` at `carrier_frequency` and
/// restarted at each carrier cycle, the restart's step BLEP-corrected (@ref reset_blep). Generator; one output.
/// @details Heavily based on Mutable Instruments' code, copyright 2016 Emilie Gillet (MIT License): MI's
/// GrainletOscillator, its sines read by @ref sine_unit and its divisions by @ref reciprocal; the carrier's three
/// shapes are evaluated together and selected per lane. `carrier_bleed` lets the carrier through under the formant.
/// Every setting ramps per sample (@ref ramp_next); the values just before a reset are read t of the way through the
/// sample (@ref ramp_subsample), as MI reads them. One sample of latency, as MI's.
struct Grainlet {
	using value_type = f32; ///< A sample.
	using step_type = f32;  ///< One step per sample.

	/// @brief What the owner sets, once per block.
	struct Settings {
		f32 carrier_frequency = 0.01F; ///< f/fs, clamped to [1e-6, 0.125]; NaN takes the lower bound.
		f32 formant_frequency = 0.01F; ///< f/fs, clamped to [1e-6, 0.25]; NaN takes the lower bound.
		f32 carrier_shape = 0.F;       ///< Clamped to [0, 1]; NaN takes 0.
		f32 carrier_bleed = 0.F;       ///< Clamped to [0, 1]; NaN takes 0.
	};

	/// @brief The clamped settings, over V.
	template <class V>
	struct CoefficientsT {
		V carrier_frequency{}; ///< The carrier's f/fs.
		V formant_frequency{}; ///< The formant's f/fs.
		V carrier_shape{};     ///< The carrier's shape.
		V carrier_bleed{};     ///< The carrier's bleed.
		// NOLINTNEXTLINE(readability-identifier-naming): `fields` is the name poly_kernel requires.
		static constexpr auto fields = std::tuple{&CoefficientsT::carrier_frequency, &CoefficientsT::formant_frequency,
		                                          &CoefficientsT::carrier_shape, &CoefficientsT::carrier_bleed};
	};
	using Coefficients = CoefficientsT<f32>;

	/// @brief The phases, the carried sample and the ramps' values, over V. StateT{} is MI's Init.
	template <class V>
	struct StateT {
		V carrier_phase{};     ///< In [0, 1).
		V formant_phase{};     ///< In [0, 1).
		V next_sample{};       ///< The sample carried into the next step.
		V carrier_frequency{}; ///< Ramped.
		V formant_frequency{}; ///< Ramped.
		V carrier_shape{};     ///< Ramped.
		V carrier_bleed{};     ///< Ramped.
		// NOLINTNEXTLINE(readability-identifier-naming): `fields` is the name poly_kernel requires.
		static constexpr auto fields = std::tuple{
		    &StateT::carrier_phase,     &StateT::formant_phase, &StateT::next_sample,  &StateT::carrier_frequency,
		    &StateT::formant_frequency, &StateT::carrier_shape, &StateT::carrier_bleed};
	};
	using State = StateT<f32>;

	/// @brief The ramps' per-sample steps, over V.
	template <class V>
	struct BlockT {
		V carrier_frequency; ///< Its step.
		V formant_frequency; ///< Its step.
		V carrier_shape;     ///< Its step.
		V carrier_bleed;     ///< Its step.
	};
	using Block = BlockT<f32>;

	/// @brief The clamped settings.
	[[nodiscard]] static Coefficients coefficients(const Settings& settings) {
		return {.carrier_frequency = clamp(settings.carrier_frequency, 1e-6F, 0.125F),
		        .formant_frequency = clamp(settings.formant_frequency, 1e-6F, 0.25F),
		        .carrier_shape = clamp(settings.carrier_shape, 0.F, 1.F),
		        .carrier_bleed = clamp(settings.carrier_bleed, 0.F, 1.F)};
	}

	/// @brief The ramps' steps to this block's targets over @p n samples.
	template <class V>
	[[nodiscard]] static BlockT<V> prepare(const CoefficientsT<V>& c, StateT<V>& s, std::size_t n) {
		const f32 inv_n = ramp_inverse(n);
		return {.carrier_frequency = ramp_step(c.carrier_frequency, s.carrier_frequency, inv_n),
		        .formant_frequency = ramp_step(c.formant_frequency, s.formant_frequency, inv_n),
		        .carrier_shape = ramp_step(c.carrier_shape, s.carrier_shape, inv_n),
		        .carrier_bleed = ramp_step(c.carrier_bleed, s.carrier_bleed, inv_n)};
	}

	/// @brief One sample over V.
	template <class V>
	[[nodiscard]] [[gnu::always_inline]] static V step(const CoefficientsT<V>& /*c*/, const BlockT<V>& b,
	                                                   StateT<V>& s) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		const V zero{0.F};
		const V one{1.F};
		V this_sample = s.next_sample;
		V next_sample = zero;
		const V f0 = ramp_next(s.carrier_frequency, b.carrier_frequency);
		const V f1 = ramp_next(s.formant_frequency, b.formant_frequency);
		const V shape = ramp_next(s.carrier_shape, b.carrier_shape);
		const V bleed = ramp_next(s.carrier_bleed, b.carrier_bleed);

		V carrier_phase = s.carrier_phase + f0;
		const auto reset = carrier_phase >= one;
		carrier_phase = select(reset, carrier_phase - one, carrier_phase);
		const V reset_time = detail::event_time(carrier_phase * reciprocal(f0));
		const V before_reset = one - reset_time;
		const V before = grainlet(one, s.formant_phase + (before_reset * f1),
		                          ramp_subsample(shape - b.carrier_shape, b.carrier_shape, before_reset),
		                          ramp_subsample(bleed - b.carrier_bleed, b.carrier_bleed, before_reset));
		const V after = grainlet(zero, zero, shape, bleed);
		reset_blep(reset, reset_time, before, after, this_sample, next_sample);

		V formant_phase = s.formant_phase + f1;
		formant_phase = select(formant_phase >= one, formant_phase - one, formant_phase);
		s.formant_phase = select(reset, reset_time * f1, formant_phase);
		s.carrier_phase = carrier_phase;
		s.next_sample = next_sample + grainlet(carrier_phase, s.formant_phase, shape, bleed);
		return this_sample;
	}

private:
	/// @brief @p x within [@p lo, @p hi], NaN taking @p lo.
	[[nodiscard]] static f32 clamp(f32 x, f32 lo, f32 hi) { return x >= lo ? std::min(x, hi) : lo; }

	/// @brief MI's carrier window at @p phase for @p shape: three shapes across [0, 1], each evaluated, one
	/// selected per lane.
	template <class V>
	[[nodiscard]] [[gnu::always_inline]] static V carrier(V phase, V shape) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		const V one{1.F};
		const V scaled = shape * V{3.F};
		const V integral = trunc_nonnegative(scaled);
		const V t = one - (scaled - integral);
		const V t3 = (t * t) * t;
		const V first = min(phase * (one + (t3 * V{15.F})), one) + V{0.75F};
		const V breakpoint = V{0.001F} + (V{0.499F} * t3);
		const V second = select(phase < breakpoint, phase * (V{0.5F} * reciprocal(breakpoint)),
		                        V{0.5F} + (((phase - breakpoint) * V{0.5F}) * reciprocal(one - breakpoint)))
		                 + V{0.75F};
		const V u = one - t;
		const V third = min(V{0.25F} + (phase * (V{0.5F} + (((u * u) * u) * V{14.5F}))), V{0.75F});
		const V p = select(integral < V{0.5F}, first, select(integral < V{1.5F}, second, third));
		return (sine_unit(p) + one) * V{0.25F};
	}

	/// @brief MI's Grainlet(): the carrier window times the formant sine plus the bleed, normalised.
	template <class V>
	[[nodiscard]] [[gnu::always_inline]] static V grainlet(V carrier_phase, V formant_phase, V shape, V bleed) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		return (carrier(carrier_phase, shape) * (sine_unit(formant_phase) + bleed)) * reciprocal(V{1.F} + bleed);
	}
};

static_assert(generator_kernel<Grainlet>);

} // namespace deluge::dsp::fp
