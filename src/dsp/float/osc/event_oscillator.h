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
#include "dsp/float/math/blep.h"
#include "dsp/float/math/events.h"
#include "dsp/float/math/param_ramp.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <tuple>

/// @file
/// @brief fp::EventOscillator: MI's event-BLEP oscillators (Oscillator, VariableShapeOscillator,
/// VariableSawOscillator) as one kernel, in float, written once over its value type.
namespace deluge::dsp::fp {

/// @brief A band-limited oscillator whose discontinuities (the wrap, the pulse-width edge, a sync reset) are each
/// corrected by a polyBLEP placed at the event's time within its sample. Generator; one output.
/// @details Heavily based on Mutable Instruments' code, copyright 2016 Emilie Gillet (MIT License): MI's
/// oscillator.h, variable_shape_oscillator.h and variable_saw_oscillator.h. Each sample carries a `next_sample` into
/// the following one (the this/next BLEP scheme), so the output is one sample late, as MI's. The events a sample
/// can hold are evaluated in MI's order with masks rather than branches, so the lanes of a pack stay in lockstep;
/// the event times use @ref reciprocal, NEON's estimate refined.
///
/// **Modes.** SAW: MI's `Oscillator<SAW>`. SLOPE: `Oscillator<SLOPE>`, a triangle whose peak sits at `pw`.
/// SHAPE: `VariableShapeOscillator`, triangle (waveshape 0) through saw (0.5) to square (1) at `pw`. SHAPE_SYNC: the
/// same, its phase reset by an internal master phase at `master_frequency` (`Render<true, false>`), with the step at
/// the reset BLEP-corrected at the reset's time. PHASE and PHASE_SYNC: `Render<false, true>` and `Render<true, true>`,
/// the master's phasor plus `phase_mod` times the (unscaled) shape, which MI's phase distortion feeds a sine with.
/// SAW_NOTCH: `VariableSawOscillator`, a saw notched at `pw` morphing (waveshape 0 → 1) to a triangle.
///
/// **Event order within a sample** (MI's): the master's reset first, at its time; then, unless a reset fell in the
/// sample with no slave event before it, the pw edge and then the wrap; then the slave restarts at the reset. At most
/// one edge and one wrap fall in a sample, since pw stays within [2f, 1 − 2f].
///
/// **Settings ramp** per sample from the last block's to this block's (@ref ramp_next): sample i of a block reads the
/// last value plus i steps, so a block's settings are reached at its end. The frequency is clamped to [1e-6, 0.25];
/// pw to [2f, 1 − 2f] at the block's frequency (0.5 once f reaches 0.25), as MI clamps it, which every point of
/// the ramp between two clamped blocks also satisfies.
struct EventOscillator {
	using value_type = f32; ///< A sample, within about ±1.
	using step_type = f32;  ///< One step per sample.

	/// The frequency range, as fractions of the sample rate (MI's kMinFrequency and kMaxFrequency).
	static constexpr f32 kLowest = 1e-6F;
	static constexpr f32 kHighest = 0.25F;
	/// The highest phase-mod amount: MI's phase distortion reaches 8.
	static constexpr f32 kHighestPhaseMod = 8.F;
	/// SAW_NOTCH's notch depth (MI's kVariableSawNotchDepth).
	static constexpr f32 kNotchDepth = 0.2F;
	/// SAW_NOTCH's output scale, 1/(1 + depth): MI divides by 1 + depth.
	static constexpr f32 kNotchScale = static_cast<f32>(1.0 / (1.0 + static_cast<double>(kNotchDepth)));

	/// @brief The waveform.
	enum class Mode : uint8_t {
		SAW,        ///< A rising ramp.
		SLOPE,      ///< A triangle whose peak sits at pw.
		SHAPE,      ///< Triangle → saw → square by waveshape, at pw.
		SHAPE_SYNC, ///< SHAPE hard-synced to the master phase.
		PHASE,      ///< The master phasor plus phase_mod times SHAPE.
		PHASE_SYNC, ///< PHASE with SHAPE synced to the master.
		SAW_NOTCH,  ///< MI's variable saw: a notched saw morphing to a triangle.
	};
	using Modes =
	    ModeList<Mode::SAW, Mode::SLOPE, Mode::SHAPE, Mode::SHAPE_SYNC, Mode::PHASE, Mode::PHASE_SYNC, Mode::SAW_NOTCH>;

	/// @brief What the owner sets, once per block.
	struct Settings {
		f32 frequency = 0.01F;      ///< f0/fs, clamped to [1e-6, 0.25]; NaN takes the lower bound.
		f32 master_frequency = 0.F; ///< The sync master's f/fs, clamped to [1e-6, 0.25]; NaN takes the lower bound.
		f32 pw = 0.5F;              ///< The edge's place in the cycle, clamped to [2f, 1 − 2f]; NaN takes 2f.
		f32 waveshape = 0.F;        ///< SHAPE's and SAW_NOTCH's morph, clamped to [0, 1]; NaN takes 0.
		f32 phase_mod = 0.F;        ///< PHASE's amount, clamped to [0, 8]; NaN takes 0.
		Mode mode = Mode::SAW;      ///< The waveform.
	};

	/// @brief The clamped settings: what this block's ramps reach, over V.
	template <class V>
	struct CoefficientsT {
		V frequency{};         ///< f0/fs.
		V master_frequency{};  ///< The master's f/fs.
		V pw{};                ///< The edge.
		V waveshape{};         ///< The morph.
		V phase_mod{};         ///< PHASE's amount.
		Mode mode = Mode::SAW; ///< Shared by every lane.
		// NOLINTNEXTLINE(readability-identifier-naming): `fields` is the name poly_kernel requires.
		static constexpr auto fields =
		    std::tuple{&CoefficientsT::frequency, &CoefficientsT::master_frequency, &CoefficientsT::pw,
		               &CoefficientsT::waveshape, &CoefficientsT::phase_mod};
	};
	using Coefficients = CoefficientsT<f32>;

	/// @brief The ramps' current values and the oscillator's phases and carried sample, over V. StateT{} starts a
	/// cycle at MI's initial settings.
	template <class V>
	struct StateT {
		V frequency{0.01F};   ///< The ramped frequency.
		V master_frequency{}; ///< The ramped master frequency.
		V pw{0.5F};           ///< The ramped pw.
		V waveshape{};        ///< The ramped waveshape.
		V phase_mod{};        ///< The ramped phase-mod amount.
		V phase{};            ///< The oscillator's phase, in [0, 1).
		V master_phase{};     ///< The master's phase, in [0, 1).
		V next_sample{};      ///< The sample carried into the next step.
		V high{};             ///< 1 once past the pw edge in this cycle, else 0.
		V previous_pw{0.5F};  ///< Last sample's pw.
		// NOLINTNEXTLINE(readability-identifier-naming): `fields` is the name poly_kernel requires.
		static constexpr auto fields = std::tuple{&StateT::frequency,    &StateT::master_frequency, &StateT::pw,
		                                          &StateT::waveshape,    &StateT::phase_mod,        &StateT::phase,
		                                          &StateT::master_phase, &StateT::next_sample,      &StateT::high,
		                                          &StateT::previous_pw};
	};
	using State = StateT<f32>;

	/// @brief The ramps' per-sample steps, over V.
	template <class V>
	struct BlockT {
		V frequency;        ///< The frequency's step.
		V master_frequency; ///< The master frequency's step.
		V pw;               ///< The pw's step.
		V waveshape;        ///< The waveshape's step.
		V phase_mod;        ///< The phase-mod amount's step.
	};
	using Block = BlockT<f32>;

	/// @brief The clamped settings.
	[[nodiscard]] static Coefficients coefficients(const Settings& settings) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		const f32 f = clamp(settings.frequency, kLowest, kHighest);
		const f32 pw = f >= kHighest ? 0.5F : clamp(settings.pw, 2.F * f, 1.F - (2.F * f));
		return {.frequency = f,
		        .master_frequency = clamp(settings.master_frequency, kLowest, kHighest),
		        .pw = pw,
		        .waveshape = clamp(settings.waveshape, 0.F, 1.F),
		        .phase_mod = clamp(settings.phase_mod, 0.F, kHighestPhaseMod),
		        .mode = settings.mode};
	}

	/// @brief The ramps' steps to this block's targets over @p n samples.
	template <class V>
	[[nodiscard]] static BlockT<V> prepare(const CoefficientsT<V>& c, StateT<V>& s, std::size_t n) {
		const f32 inv_n = ramp_inverse(n);
		return {.frequency = ramp_step(c.frequency, s.frequency, inv_n),
		        .master_frequency = ramp_step(c.master_frequency, s.master_frequency, inv_n),
		        .pw = ramp_step(c.pw, s.pw, inv_n),
		        .waveshape = ramp_step(c.waveshape, s.waveshape, inv_n),
		        .phase_mod = ramp_step(c.phase_mod, s.phase_mod, inv_n)};
	}

	/// @brief One sample over V.
	template <Mode M, class V>
	[[nodiscard]] [[gnu::always_inline]] static V step(const CoefficientsT<V>& /*c*/, const BlockT<V>& b,
	                                                   StateT<V>& s) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		constexpr bool kSync = M == Mode::SHAPE_SYNC || M == Mode::PHASE_SYNC;
		constexpr bool kPhase = M == Mode::PHASE || M == Mode::PHASE_SYNC;
		const V zero{0.F};
		const V one{1.F};
		const V f = ramp_next(s.frequency, b.frequency);
		const V pw = ramp_next(s.pw, b.pw);
		const V waveshape = ramp_next(s.waveshape, b.waveshape);
		const V master_frequency = ramp_next(s.master_frequency, b.master_frequency);
		const V phase_mod = ramp_next(s.phase_mod, b.phase_mod);

		V this_sample = s.next_sample;
		V next_sample = zero;
		V phase = s.phase + f;
		const V inv_f = reciprocal(f);
		V out{};

		if constexpr (M == Mode::SAW) {
			const auto wrap = phase >= one;
			phase = select(wrap, phase - one, phase);
			const V t = detail::event_time(phase * inv_f);
			this_sample = select(wrap, this_sample - this_blep(t), this_sample);
			next_sample = select(wrap, next_sample - next_blep(t), next_sample);
			next_sample = next_sample + phase;
			out = (V{2.F} * this_sample) - one;
		}
		else if constexpr (M == Mode::SAW_NOTCH) {
			const V slope_up = reciprocal(pw);
			const V slope_down = reciprocal(one - pw);
			const V triangle_amount = waveshape;
			const V notch_amount = one - waveshape;
			const V triangle_step = ((slope_up + slope_down) * f) * triangle_amount;

			// The notch, crossed by a cycle below it; else the wrap.
			const auto low = s.high < V{0.5F};
			const auto edge = detail::both(low, phase >= pw);
			const V edge_time = detail::event_time((phase - pw) * reciprocal((s.previous_pw - pw) + f));
			const V notch = ((V{kNotchDepth} + one) - pw) * notch_amount;
			const V edge_this = (notch * this_blep(edge_time)) - (triangle_step * this_integrated_blep(edge_time));
			const V edge_next = (notch * next_blep(edge_time)) - (triangle_step * next_integrated_blep(edge_time));
			this_sample = select(edge, this_sample + edge_this, this_sample);
			next_sample = select(edge, next_sample + edge_next, next_sample);

			const auto wrap = detail::both(detail::either(s.high > V{0.5F}, phase < pw), phase >= one);
			phase = select(wrap, phase - one, phase);
			const V wrap_time = detail::event_time(phase * inv_f);
			const V drop = V{kNotchDepth + 1.F} * notch_amount;
			const V wrap_this = (triangle_step * this_integrated_blep(wrap_time)) - (drop * this_blep(wrap_time));
			const V wrap_next = (triangle_step * next_integrated_blep(wrap_time)) - (drop * next_blep(wrap_time));
			this_sample = select(wrap, this_sample + wrap_this, this_sample);
			next_sample = select(wrap, next_sample + wrap_next, next_sample);
			s.high = select(wrap, zero, select(edge, one, s.high));

			const auto below = phase < pw;
			const V notch_saw = select(below, phase, V{1.F + kNotchDepth});
			const V triangle = select(below, phase * slope_up, one - ((phase - pw) * slope_down));
			next_sample = next_sample + ((notch_saw * notch_amount) + (triangle * triangle_amount));
			s.previous_pw = pw;
			out = ((V{2.F} * this_sample) - one) * V{kNotchScale};
		}
		else {
			const V slope_up = reciprocal(pw);
			const V slope_down = reciprocal(one - pw);
			V square_amount = zero;
			V triangle_amount = one;
			if constexpr (M != Mode::SLOPE) {
				square_amount = max(waveshape - V{0.5F}, zero) * V{2.F};
				triangle_amount = max(one - (waveshape * V{2.F}), zero);
			}
			const V triangle_step = ((slope_up + slope_down) * f) * triangle_amount;

			// The master's phase, and in the sync modes its reset of the slave, at the reset's time within the sample.
			// `events` holds in every lane but one whose reset came with no slave event before it, where MI skips
			// the edge and the wrap: the slave restarts from the reset regardless.
			V master_phase = s.master_phase;
			auto events = zero <= one;
			auto reset = zero > one;
			V reset_time = zero;
			if constexpr (kSync || kPhase) {
				const V advanced = master_phase + master_frequency;
				reset = advanced >= one;
				master_phase = select(reset, advanced - one, advanced);
				if constexpr (kSync) {
					reset_time = detail::event_time(master_phase * reciprocal(master_frequency));
					V at_reset = s.phase + ((one - reset_time) * f);
					const auto wrapped = at_reset >= one;
					at_reset = select(wrapped, at_reset - one, at_reset);
					const auto edged = detail::both(s.high < V{0.5F}, at_reset >= pw);
					const V value = naive_shape(at_reset, pw, slope_up, slope_down, triangle_amount, square_amount);
					this_sample = select(reset, this_sample - (value * this_blep(reset_time)), this_sample);
					next_sample = select(reset, next_sample - (value * next_blep(reset_time)), next_sample);
					events = detail::either(advanced < one, detail::either(wrapped, edged));
				}
			}

			// The pw edge, crossed by a cycle still below it.
			const auto edge = detail::both(events, detail::both(s.high < V{0.5F}, phase >= pw));
			V edge_time{};
			if constexpr (M == Mode::SLOPE) {
				edge_time = detail::event_time((phase - pw) * inv_f);
			}
			else {
				edge_time = detail::event_time((phase - pw) * reciprocal((s.previous_pw - pw) + f));
			}
			const V edge_this =
			    (square_amount * this_blep(edge_time)) - (triangle_step * this_integrated_blep(edge_time));
			const V edge_next =
			    (square_amount * next_blep(edge_time)) - (triangle_step * next_integrated_blep(edge_time));
			this_sample = select(edge, this_sample + edge_this, this_sample);
			next_sample = select(edge, next_sample + edge_next, next_sample);
			V high = select(edge, one, s.high);

			// The wrap, once past the edge.
			const auto wrap = detail::both(events, detail::both(high > V{0.5F}, phase >= one));
			phase = select(wrap, phase - one, phase);
			const V wrap_time = detail::event_time(phase * inv_f);
			const V wrap_this =
			    (triangle_step * this_integrated_blep(wrap_time)) - ((one - triangle_amount) * this_blep(wrap_time));
			const V wrap_next =
			    (triangle_step * next_integrated_blep(wrap_time)) - ((one - triangle_amount) * next_blep(wrap_time));
			this_sample = select(wrap, this_sample + wrap_this, this_sample);
			next_sample = select(wrap, next_sample + wrap_next, next_sample);
			high = select(wrap, zero, high);

			if constexpr (kSync) {
				phase = select(reset, reset_time * f, phase);
				high = select(reset, zero, high);
			}
			s.high = high;
			s.master_phase = master_phase;

			next_sample = next_sample + naive_shape(phase, pw, slope_up, slope_down, triangle_amount, square_amount);
			s.previous_pw = pw;

			if constexpr (kPhase) {
				V phasor = master_phase;
				if constexpr (kSync) {
					// MI's window against the wrap's discontinuity, and its asymmetry on the phasor.
					const V w = (V{4.F} * (one - master_phase)) * master_phase;
					this_sample = this_sample * (w * (V{2.F} - w));
					const V p2 = phasor * phasor;
					phasor = phasor + ((((p2 * p2) - phasor) * abs(pw - V{0.5F})) * V{2.F});
				}
				out = phasor + (phase_mod * this_sample);
			}
			else {
				out = (V{2.F} * this_sample) - one;
			}
		}

		s.phase = phase;
		s.next_sample = next_sample;
		return out;
	}

private:
	/// @brief @p x within [@p lo, @p hi], NaN taking @p lo.
	[[nodiscard]] static f32 clamp(f32 x, f32 lo, f32 hi) { return x >= lo ? std::min(x, hi) : lo; }

	/// @brief MI's naive variable-shape sample at @p phase: the saw pulled towards the square, then the triangle.
	template <class V>
	[[nodiscard]] [[gnu::always_inline]] static V naive_shape(V phase, V pw, V slope_up, V slope_down,
	                                                          V triangle_amount, V square_amount) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		const auto below = phase < pw;
		const V square = select(below, V{0.F}, V{1.F});
		const V triangle = select(below, phase * slope_up, V{1.F} - ((phase - pw) * slope_down));
		V saw = phase;
		saw = saw + ((square - saw) * square_amount);
		saw = saw + ((triangle - saw) * triangle_amount);
		return saw;
	}
};

static_assert(generator_kernel<EventOscillator>);

} // namespace deluge::dsp::fp
