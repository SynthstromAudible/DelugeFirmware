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
/// @brief fp::ZOscillator: MI's Z oscillator, a formant sine on a contoured carrier with a discontinuity at twice
/// the carrier frequency, in float, written once over its value type.
namespace deluge::dsp::fp {

/// @brief MI's Z(): a formant sine at `formant_frequency` restarted on a discontinuity phase running at twice the
/// carrier frequency, ramped down across it and shaped by a carrier contour (`carrier_shape`); `mode` sets the
/// formant's phase shift and offset. Each restart's step is BLEP-corrected (@ref reset_blep). Generator; one output.
/// @details Heavily based on Mutable Instruments' code, copyright 2016 Emilie Gillet (MIT License): MI's
/// ZOscillator, its sines read by @ref sine_unit, its mode and shape branches evaluated together and selected per
/// lane, its division by @ref reciprocal. Every setting ramps per sample; the values just before a reset are read t of
/// the way through the sample (@ref ramp_subsample). One sample of latency, as MI's.
struct ZOscillator {
	using value_type = f32; ///< A sample.
	using step_type = f32;  ///< One step per sample.

	/// @brief What the owner sets, once per block.
	struct Settings {
		f32 carrier_frequency = 0.01F; ///< f/fs, clamped to [1e-6, 0.125]; NaN takes the lower bound.
		f32 formant_frequency = 0.01F; ///< f/fs, clamped to [1e-6, 0.25]; NaN takes the lower bound.
		f32 carrier_shape = 0.F;       ///< Clamped to [0, 1]; NaN takes 0.
		f32 mode = 0.F;                ///< Clamped to [0, 1]; NaN takes 0.
	};

	/// @brief The clamped settings, over V.
	template <class V>
	struct CoefficientsT {
		V carrier_frequency{}; ///< The carrier's f/fs.
		V formant_frequency{}; ///< The formant's f/fs.
		V carrier_shape{};     ///< The contour's shape.
		V mode{};              ///< The formant's phase shift and offset.
		// NOLINTNEXTLINE(readability-identifier-naming): `fields` is the name poly_kernel requires.
		static constexpr auto fields = std::tuple{&CoefficientsT::carrier_frequency, &CoefficientsT::formant_frequency,
		                                          &CoefficientsT::carrier_shape, &CoefficientsT::mode};
	};
	using Coefficients = CoefficientsT<f32>;

	/// @brief The phases, the carried sample and the ramps' values, over V. StateT{} is MI's Init.
	template <class V>
	struct StateT {
		V carrier_phase{};       ///< In [0, 1).
		V discontinuity_phase{}; ///< In [0, 1), at twice the carrier frequency.
		V formant_phase{};       ///< In [0, 1).
		V next_sample{};         ///< The sample carried into the next step.
		V carrier_frequency{};   ///< Ramped.
		V formant_frequency{};   ///< Ramped.
		V carrier_shape{};       ///< Ramped.
		V mode{};                ///< Ramped.
		// NOLINTNEXTLINE(readability-identifier-naming): `fields` is the name poly_kernel requires.
		static constexpr auto fields = std::tuple{
		    &StateT::carrier_phase,     &StateT::discontinuity_phase, &StateT::formant_phase, &StateT::next_sample,
		    &StateT::carrier_frequency, &StateT::formant_frequency,   &StateT::carrier_shape, &StateT::mode};
	};
	using State = StateT<f32>;

	/// @brief The ramps' per-sample steps, over V.
	template <class V>
	struct BlockT {
		V carrier_frequency; ///< Its step.
		V formant_frequency; ///< Its step.
		V carrier_shape;     ///< Its step.
		V mode;              ///< Its step.
	};
	using Block = BlockT<f32>;

	/// @brief The clamped settings.
	[[nodiscard]] static Coefficients coefficients(const Settings& settings) {
		return {.carrier_frequency = clamp(settings.carrier_frequency, 1e-6F, 0.125F),
		        .formant_frequency = clamp(settings.formant_frequency, 1e-6F, 0.25F),
		        .carrier_shape = clamp(settings.carrier_shape, 0.F, 1.F),
		        .mode = clamp(settings.mode, 0.F, 1.F)};
	}

	/// @brief The ramps' steps to this block's targets over @p n samples.
	template <class V>
	[[nodiscard]] static BlockT<V> prepare(const CoefficientsT<V>& c, StateT<V>& s, std::size_t n) {
		const f32 inv_n = ramp_inverse(n);
		return {.carrier_frequency = ramp_step(c.carrier_frequency, s.carrier_frequency, inv_n),
		        .formant_frequency = ramp_step(c.formant_frequency, s.formant_frequency, inv_n),
		        .carrier_shape = ramp_step(c.carrier_shape, s.carrier_shape, inv_n),
		        .mode = ramp_step(c.mode, s.mode, inv_n)};
	}

	/// @brief One sample over V.
	template <class V>
	[[nodiscard]] [[gnu::always_inline]] static V step(const CoefficientsT<V>& /*c*/, const BlockT<V>& b,
	                                                   StateT<V>& s) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		const V zero{0.F};
		const V one{1.F};
		const V half{0.5F};
		V this_sample = s.next_sample;
		V next_sample = zero;
		const V f0 = ramp_next(s.carrier_frequency, b.carrier_frequency);
		const V f1 = ramp_next(s.formant_frequency, b.formant_frequency);
		const V shape = ramp_next(s.carrier_shape, b.carrier_shape);
		const V mode = ramp_next(s.mode, b.mode);

		const V two_f0 = V{2.F} * f0;
		V discontinuity_phase = s.discontinuity_phase + two_f0;
		V carrier_phase = s.carrier_phase + f0;
		const auto reset = discontinuity_phase >= one;
		discontinuity_phase = select(reset, discontinuity_phase - one, discontinuity_phase);
		const V reset_time = detail::event_time(discontinuity_phase * reciprocal(two_f0));
		const auto carrier_wrapped = carrier_phase >= one;
		const V before_reset = one - reset_time;
		const V before = z(select(carrier_wrapped, one, half), one, s.formant_phase + (before_reset * f1),
		                   ramp_subsample(shape - b.carrier_shape, b.carrier_shape, before_reset),
		                   ramp_subsample(mode - b.mode, b.mode, before_reset));
		const V after = z(select(carrier_wrapped, zero, half), zero, zero, shape, mode);
		reset_blep(reset, reset_time, before, after, this_sample, next_sample);

		V formant_phase = s.formant_phase + f1;
		formant_phase = select(formant_phase >= one, formant_phase - one, formant_phase);
		s.formant_phase = select(reset, reset_time * f1, formant_phase);
		carrier_phase = select(detail::both(reset, carrier_phase > one), discontinuity_phase * half, carrier_phase);
		carrier_phase = select(carrier_phase >= one, carrier_phase - one, carrier_phase);
		s.carrier_phase = carrier_phase;
		s.discontinuity_phase = discontinuity_phase;
		s.next_sample = next_sample + z(carrier_phase, discontinuity_phase, s.formant_phase, shape, mode);
		return this_sample;
	}

private:
	/// @brief @p x within [@p lo, @p hi], NaN taking @p lo.
	[[nodiscard]] static f32 clamp(f32 x, f32 lo, f32 hi) { return x >= lo ? std::min(x, hi) : lo; }

	/// @brief MI's Z(c, d, f, shape, mode), its branches evaluated together and selected per lane.
	template <class V>
	[[nodiscard]] [[gnu::always_inline]] static V z(V c, V d, V f, V shape, V mode) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		const V one{1.F};
		V ramp_down = V{0.5F} * (one + sine_unit((V{0.5F} * d) + V{0.25F}));
		const auto low = mode < V{0.333F};
		const auto middle = mode < V{0.666F};
		const V high_shift = V{0.7495F} - ((mode - V{0.33F}) * V{0.75F});
		const V phase_shift = select(low, V{0.25F} + (mode * V{1.5F}), high_shift);
		const V offset = select(low, one, select(middle, V{0.F} - sine_unit(high_shift), V{0.001F}));
		const V discontinuity = sine_unit(f + phase_shift);
		const auto contoured = shape < V{0.5F};
		const V doubled = shape * V{2.F};
		ramp_down = select(detail::both(contoured, c >= V{0.5F}), ramp_down * doubled, ramp_down);
		const V contour =
		    select(contoured, one + ((sine_unit(c + V{0.25F}) - one) * doubled), sine_unit(c + (shape * V{0.5F})));
		return ((ramp_down * (offset + discontinuity)) - offset) * contour;
	}
};

static_assert(generator_kernel<ZOscillator>);

} // namespace deluge::dsp::fp
