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
#include "dsp/core/stereo_of.h"
#include "dsp/float/delay/delay_line.h"
#include "dsp/float/filter/svf.h"
#include "dsp/float/math/detail.h"
#include "dsp/float/math/param_ramp.h"

#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <tuple>
#include <type_traits>

/// @file
/// @brief fp::String: a Karplus-Strong string with dispersion, over delay lines its owner holds, in float, written once
/// over its value type.
namespace deluge::dsp::fp {

/// @brief One string per copy: a delay line read with Hermite interpolation, a stiffness allpass (DISPERSION), the
/// excitation added, a 3-tap FIR damping filter and a low-pass in the loop, and a second, linear tap at the pickup
/// position. A mixer (excitation, dispersion noise in ±1) with a stereo output (out: the string; aux: the pickup tap)
/// and owner-held Memory.
/// @details Heavily based on Mutable Instruments' code, copyright 2015 Emilie Gillet (MIT License): MI's
/// string.cc, `String::ProcessInternal`, adapted to physical settings (the voicing layer computes them from MI's
/// knobs), to per-lane `select`s in place of its branches, and to owner-held lines.
///
/// **Per block** (`coefficients`, scalar, so it may divide): the period 1/f clamped to [4, line_length − 4], the
/// reduced-rate ratio, the loop low-pass's terms (fp::Svf's section at Q 0.5), and every dispersion-derived value
/// (stretch point, allpass gain, noise and bridge amounts). **Per sample**, ramped linearly from the last block's value
/// to this block's target: the period, the pickup delay, the delay compensation, the FIR's damping and brightness.
///
/// **Low notes.** When the period exceeds the line, the loop steps at the reduced rate `src_ratio` < 1: each sample
/// adds the ratio to a phase, and a lane's loop commits a step (its filters, its write index, its fill count) only
/// where the phase wrapped; the output crossfades the last two steps by the phase. The step is computed in every lane
/// and committed by mask, so lanes at different rates share one pack. The line is written at its write index every
/// sample but the index moves only on a commit: the slot at the write index is never read before it is rewritten.
///
/// **Unwritten memory.** Each lane counts the samples written to each line (`filled`, up to its length) and reads a
/// tap older than that as 0, so neither memory the owner never zeroed nor a parked lane's old note is ever heard.
///
/// **Memory layout** is the template's @p L (fp::delay::Layout): one Memory serves every Poly lane, each line sized
/// with fp::delay::storage_size<L, V>. MI's string model uses 2048 and 1024 samples, its macro-oscillator 1024
/// and 256.
template <delay::Layout L = delay::Layout::CONTIGUOUS>
struct String {
	using value_type = f32; ///< A sample.
	using step_type = f32;  ///< One step per sample.

	/// @brief MI's `ProcessInternal<false>` and `<true>`.
	enum class Mode : uint8_t {
		PLAIN,      ///< The string alone.
		DISPERSION, ///< With the stiffness allpass, the noise-modulated period and the curved bridge.
	};
	using Modes = ModeList<Mode::PLAIN, Mode::DISPERSION>;

	/// @brief The owner's lines: the string and the stiffness allpass's.
	struct Memory {
		delay::Line string;  ///< The string's line.
		delay::Line stretch; ///< The stiffness allpass's line (DISPERSION).
		/// Whether both lines are there: until they are, Mono and Poly render the string silent.
		[[nodiscard]] bool valid() const {
			// Indices are integers held in floats, exact below 2^23 with the guard samples: lines up to 2^22.
			constexpr uint32_t kLongest = 1U << 22;
			return string.data != nullptr && stretch.data != nullptr && string.length >= 16 && stretch.length >= 8
			       && string.length <= kLongest && stretch.length <= kLongest;
		}
	};

	/// @brief What the owner sets, once per block from the voicing layer. NaN takes each lower bound.
	struct Settings {
		f32 frequency = 220.f / 44100.f;      ///< f0/fs, clamped to [1e-5, 0.25].
		f32 damping = 0.99f;                  ///< The loop's gain per step (the FIR's), [0, 1].
		f32 brightness = 0.5f;                ///< The FIR's brightness, [0, 1]: 1 passes, 0 averages.
		f32 loop_cutoff = 0.25f;              ///< fc/fs of the loop's Q-0.5 low-pass, [1e-4, 0.49].
		f32 delay_compensation = 1.f;         ///< The period's factor that offsets the low-pass's delay, [0.75, 1].
		f32 dispersion = 0.f;                 ///< [−1, 1]: stiffness above 0, a curved bridge below; NaN takes 0.
		f32 position = 0.3f;                  ///< The pickup tap as a fraction of the period, [0, 1].
		f32 noise_filter = 0.5f;              ///< The dispersion noise's one-pole coefficient, [1e-4, 1].
		f32 dc_pole = 1.f - (20.f / 44100.f); ///< The curved bridge's DC blocker, [0.9, 0.99999].
		f32 line_length = 2048.f; ///< Memory::string's length, [16, 2^22], at most the line given (asserted).
		Mode mode = Mode::PLAIN;  ///< PLAIN or DISPERSION.
	};

	/// @brief The block's targets and terms, over V.
	template <class V>
	struct CoefficientsT {
		V delay{};          ///< The period in steps.
		V comb_delay{};     ///< The pickup tap's delay.
		V compensation{};   ///< The period's low-pass compensation.
		V fir_damping{};    ///< The FIR's gain.
		V fir_brightness{}; ///< The FIR's brightness.
		V src_ratio{};      ///< Steps per sample: 1, or below 1 for a period longer than the line.
		V stretch_point{};  ///< The allpass's share of the period.
		V noise_amount{};   ///< The noise's depth on the period.
		V bridge_curving{}; ///< The curved bridge's depth on the period.
		V ac_blocking{};    ///< The DC-blocked blend.
		V ap_gain{};        ///< The allpass's gain.
		V noise_filter{};   ///< The noise's one-pole coefficient.
		V noise_scale{};    ///< 1/(0.2 + noise_filter).
		V a1{};             ///< The low-pass's 1/(1 + g(g + 2)).
		V a2{};             ///< g·a1.
		V a3{};             ///< g·a2.
		V dc_pole{};        ///< The DC blocker's pole.
		Mode mode = Mode::PLAIN;
		// NOLINTNEXTLINE(readability-identifier-naming): `fields` is the name poly_kernel requires.
		static constexpr auto fields = std::tuple{&CoefficientsT::delay,
		                                          &CoefficientsT::comb_delay,
		                                          &CoefficientsT::compensation,
		                                          &CoefficientsT::fir_damping,
		                                          &CoefficientsT::fir_brightness,
		                                          &CoefficientsT::src_ratio,
		                                          &CoefficientsT::stretch_point,
		                                          &CoefficientsT::noise_amount,
		                                          &CoefficientsT::bridge_curving,
		                                          &CoefficientsT::ac_blocking,
		                                          &CoefficientsT::ap_gain,
		                                          &CoefficientsT::noise_filter,
		                                          &CoefficientsT::noise_scale,
		                                          &CoefficientsT::a1,
		                                          &CoefficientsT::a2,
		                                          &CoefficientsT::a3,
		                                          &CoefficientsT::dc_pole};
	};
	using Coefficients = CoefficientsT<f32>;

	/// @brief The ramps' current values, the loop's filters, the lines' indices and fill counts, over V. StateT{} is a
	/// silent string with nothing written.
	template <class V>
	struct StateT {
		V delay{};            ///< The period, ramping.
		V comb_delay{};       ///< The pickup tap's delay, ramping.
		V compensation{};     ///< The compensation, ramping.
		V fir_damping{};      ///< The FIR's gain, ramping.
		V fir_brightness{};   ///< The FIR's brightness, ramping.
		V src_phase{};        ///< The reduced rate's phase.
		V write_index{};      ///< The string line's write index.
		V stretch_index{};    ///< The stiffness line's write index.
		V filled{};           ///< Samples written to the string line, up to its length.
		V stretch_filled{};   ///< Samples written to the stiffness line, up to its length.
		V fir_x1{};           ///< The FIR's last input.
		V fir_x2{};           ///< The FIR's input before that.
		V ic1{};              ///< The low-pass's band-pass integrator.
		V ic2{};              ///< The low-pass's low-pass integrator.
		V dc_x{};             ///< The DC blocker's last input.
		V dc_y{};             ///< The DC blocker's last output.
		V dispersion_noise{}; ///< The filtered noise.
		V curved_bridge{};    ///< The bridge's last bend.
		V out_prev{};         ///< The step before the last, out.
		V out_cur{};          ///< The last step, out.
		V aux_prev{};         ///< The step before the last, aux.
		V aux_cur{};          ///< The last step, aux.
		// NOLINTNEXTLINE(readability-identifier-naming): `fields` is the name poly_kernel requires.
		static constexpr auto fields = std::tuple{&StateT::delay,
		                                          &StateT::comb_delay,
		                                          &StateT::compensation,
		                                          &StateT::fir_damping,
		                                          &StateT::fir_brightness,
		                                          &StateT::src_phase,
		                                          &StateT::write_index,
		                                          &StateT::stretch_index,
		                                          &StateT::filled,
		                                          &StateT::stretch_filled,
		                                          &StateT::fir_x1,
		                                          &StateT::fir_x2,
		                                          &StateT::ic1,
		                                          &StateT::ic2,
		                                          &StateT::dc_x,
		                                          &StateT::dc_y,
		                                          &StateT::dispersion_noise,
		                                          &StateT::curved_bridge,
		                                          &StateT::out_prev,
		                                          &StateT::out_cur,
		                                          &StateT::aux_prev,
		                                          &StateT::aux_cur};
	};
	using State = StateT<f32>;

	/// @brief The ramps' per-sample steps, over V.
	template <class V>
	struct BlockT {
		V delay;          ///< The period's step.
		V comb_delay;     ///< The pickup delay's step.
		V compensation;   ///< The compensation's step.
		V fir_damping;    ///< The FIR gain's step.
		V fir_brightness; ///< The FIR brightness's step.
	};
	using Block = BlockT<f32>;

	/// @brief The clamped settings and the block's derived terms (scalar, so it divides).
	[[nodiscard]] static Coefficients coefficients(const Settings& settings) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		const f32 f = clamp(settings.frequency, 1e-5f, 0.25f);
		const f32 length = clamp(settings.line_length, 16.f, 4194304.f);
		const f32 delay = std::min(std::max(1.f / f, 4.f), length - 4.f);
		f32 src_ratio = delay * f;
		if (src_ratio >= 0.9999f) {
			src_ratio = 1.f;
		}
		// NaN takes 0, no dispersion, rather than the lower bound: −1 would be a full curved bridge.
		const f32 dispersion = std::isnan(settings.dispersion) ? 0.f : clamp(settings.dispersion, -1.f, 1.f);
		const f32 stretch_point = dispersion <= 0.f ? 0.f : dispersion * (2.f - dispersion) * 0.475f;
		const f32 noise = dispersion > 0.75f ? 4.f * (dispersion - 0.75f) : 0.f;
		const f32 bridge = dispersion < 0.f ? -dispersion : 0.f;
		const f32 noise_filter = clamp(settings.noise_filter, 1e-4f, 1.f);
		const f32 fc = clamp(settings.loop_cutoff, 1e-4f, 0.49f);
		const auto g = static_cast<f32>(detail::tan_pi(static_cast<double>(fc)));
		const f32 a1 = 1.f / (1.f + (g * (g + 2.f)));
		const f32 a2 = g * a1;
		return {.delay = delay,
		        .comb_delay = delay * clamp(settings.position, 0.f, 1.f),
		        .compensation = clamp(settings.delay_compensation, 0.75f, 1.f),
		        .fir_damping = clamp(settings.damping, 0.f, 1.f),
		        .fir_brightness = clamp(settings.brightness, 0.f, 1.f),
		        .src_ratio = src_ratio,
		        .stretch_point = stretch_point,
		        .noise_amount = noise * noise * 0.025f,
		        .bridge_curving = bridge * bridge * 0.01f,
		        .ac_blocking = bridge,
		        .ap_gain = -0.618f * dispersion / (0.15f + std::abs(dispersion)),
		        .noise_filter = noise_filter,
		        .noise_scale = 1.f / (0.2f + noise_filter),
		        .a1 = a1,
		        .a2 = a2,
		        .a3 = g * a2,
		        .dc_pole = clamp(settings.dc_pole, 0.9f, 0.99999f),
		        .mode = settings.mode};
	}

	/// @brief The ramps' steps for a block of @p n samples. A lane with nothing written yet (fresh, or reset) starts
	/// its ramps at their targets; a lane at the full rate holds its phase at 1.
	template <class V>
	[[nodiscard]] static BlockT<V> prepare(const CoefficientsT<V>& c, StateT<V>& s, std::size_t n) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		const auto fresh = s.filled < V{1.f};
		s.delay = select(fresh, c.delay, s.delay);
		s.comb_delay = select(fresh, c.comb_delay, s.comb_delay);
		s.compensation = select(fresh, c.compensation, s.compensation);
		s.fir_damping = select(fresh, c.fir_damping, s.fir_damping);
		s.fir_brightness = select(fresh, c.fir_brightness, s.fir_brightness);
		s.src_phase = select(c.src_ratio >= V{1.f}, V{1.f}, s.src_phase);
		const f32 inv_n = ramp_inverse(n);
		return {.delay = ramp_step(c.delay, s.delay, inv_n),
		        .comb_delay = ramp_step(c.comb_delay, s.comb_delay, inv_n),
		        .compensation = ramp_step(c.compensation, s.compensation, inv_n),
		        .fir_damping = ramp_step(c.fir_damping, s.fir_damping, inv_n),
		        .fir_brightness = ramp_step(c.fir_brightness, s.fir_brightness, inv_n)};
	}

	/// @brief One sample over V: excitation @p x, dispersion noise @p noise; returns {out, aux}.
	template <Mode M, class V>
	[[nodiscard]] [[gnu::always_inline]] static StereoOf<V> step(const CoefficientsT<V>& c, const BlockT<V>& b,
	                                                             StateT<V>& s, std::type_identity_t<V> x,
	                                                             std::type_identity_t<V> noise, const Memory& m) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		const V one{1.f};
		const V zero{0.f};
		V phase = s.src_phase + c.src_ratio;
		const auto commit = phase > one;
		phase = select(commit, phase - one, phase);
		s.src_phase = phase;
		// Each ramp advances first and the step reads its new value (MI's order), so ramp_next's own return goes
		// unused.
		static_cast<void>(ramp_next(s.delay, b.delay));
		static_cast<void>(ramp_next(s.comb_delay, b.comb_delay));
		static_cast<void>(ramp_next(s.compensation, b.compensation));
		static_cast<void>(ramp_next(s.fir_damping, b.fir_damping));
		static_cast<void>(ramp_next(s.fir_brightness, b.fir_brightness));

		const V string_length{static_cast<f32>(m.string.length)};
		// Settings::line_length bounded the period; it must not promise more line than the Memory holds, or every note
		// below the line's lowest would play at that lowest pitch instead of taking the reduced rate.
		assert(max_lane(c.delay) <= static_cast<f32>(m.string.length) - 4.f);
		// The read delay: the period less the low-pass's delay (by the compensation) and the FIR's one step.
		V d = (s.delay * s.compensation) - one;
		V sample{};
		if constexpr (M == Mode::DISPERSION) {
			const V dn = s.dispersion_noise + (c.noise_filter * ((noise * c.noise_scale) - s.dispersion_noise));
			const V fm = (one + (dn * c.noise_amount)) - (s.curved_bridge * c.bridge_curving);
			d = clamp_delay(d * fm, string_length);
			const V stretch_length{static_cast<f32>(m.stretch.length)};
			// The allpass's share, held to its line before the main delay is taken from the period, so a short
			// stiffness line (MI's macro-oscillator's 256) shortens the allpass, not the period.
			const V ap = min(d * c.stretch_point, stretch_length - one);
			const V main = d - ap;
			// The allpass runs only where both parts are at least 4 steps, as MI's branch.
			const auto use_ap = select(ap >= V{4.f}, main, zero) >= V{4.f};
			const V h = guarded_hermite(m.string, s.write_index, select(use_ap, main, d), s.filled, string_length);
			const V ap_delay = trunc_nonnegative(ap);
			const V read = guarded(delay::read<L>(m.stretch, s.stretch_index, ap_delay),
			                       select(ap_delay <= s.stretch_filled, one, zero), s.stretch_filled, stretch_length);
			const V written = h + (c.ap_gain * read);
			delay::write<L>(m.stretch, s.stretch_index, written);
			const V stretched = select(use_ap, read - (written * c.ap_gain), h);
			const auto advance_stretch = select(commit, select(use_ap, one, zero), zero) > zero;
			s.stretch_index = select(advance_stretch, delay::step_back(m.stretch, s.stretch_index), s.stretch_index);
			s.stretch_filled = select(advance_stretch, min(s.stretch_filled + one, stretch_length), s.stretch_filled);
			// The DC-blocked blend for a curved bridge, and the bridge's bend for the next step.
			const V dc_y = (c.dc_pole * s.dc_y) + (stretched - s.dc_x);
			const V blended = stretched + (c.ac_blocking * (dc_y - stretched));
			const V value = abs(blended) - V{0.025f};
			const V bend = (abs(value) + value) * select(blended > zero, one, V{-1.5f});
			s.dc_x = select(commit, stretched, s.dc_x);
			s.dc_y = select(commit, dc_y, s.dc_y);
			s.dispersion_noise = select(commit, dn, s.dispersion_noise);
			s.curved_bridge = select(commit, bend, s.curved_bridge);
			sample = blended;
		}
		else {
			d = clamp_delay(d, string_length);
			sample = guarded_hermite(m.string, s.write_index, d, s.filled, string_length);
		}
		sample = sample + x;

		// The FIR damping filter (its centre tap one step back), then the low-pass.
		const V h0 = (one + s.fir_brightness) * V{0.5f};
		const V h1 = (one - s.fir_brightness) * V{0.25f};
		const V fir = s.fir_damping * ((h0 * s.fir_x1) + (h1 * (sample + s.fir_x2)));
		s.fir_x2 = select(commit, s.fir_x1, s.fir_x2);
		s.fir_x1 = select(commit, sample, s.fir_x1);
		V ic1 = s.ic1;
		V ic2 = s.ic2;
		V low = zero;
		static_cast<void>(svf_tick(c.a1, c.a2, c.a3, ic1, ic2, fir, low));
		s.ic1 = select(commit, ic1, s.ic1);
		s.ic2 = select(commit, ic2, s.ic2);

		delay::write<L>(m.string, s.write_index, low);
		s.write_index = select(commit, delay::step_back(m.string, s.write_index), s.write_index);
		s.filled = select(commit, min(s.filled + one, string_length), s.filled);
		const V comb = min(s.comb_delay, string_length - V{2.f});
		const V tap = delay::read_linear<L>(m.string, s.write_index, comb);
		const V di = trunc_nonnegative(comb);
		const V aux =
		    guarded(tap, select(di >= one, select(di + one <= s.filled, one, zero), zero), s.filled, string_length);

		s.out_prev = select(commit, s.out_cur, s.out_prev);
		s.out_cur = select(commit, low, s.out_cur);
		s.aux_prev = select(commit, s.aux_cur, s.aux_prev);
		s.aux_cur = select(commit, aux, s.aux_cur);
		return {.left = s.out_prev + ((s.out_cur - s.out_prev) * phase),
		        .right = s.aux_prev + ((s.aux_cur - s.aux_prev) * phase)};
	}

private:
	/// @p x clamped to [@p lo, @p hi]; NaN takes @p lo.
	[[nodiscard]] static f32 clamp(f32 x, f32 lo, f32 hi) { return std::min(x >= lo ? x : lo, hi); }

	/// A read delay held to the Hermite read's range, [1, length − 4].
	template <class V>
	[[nodiscard]] [[gnu::always_inline]] static V clamp_delay(V d, V length) {
		return min(max(d, V{1.f}), length - V{4.f});
	}

	/// @p value where its taps have all been written (@p ok is 1) or the line is full, else 0.
	template <class V>
	[[nodiscard]] [[gnu::always_inline]] static V guarded(V value, V ok, V filled, V length) {
		return select(filled >= length, value, select(ok > V{0.5f}, value, V{0.f}));
	}

	/// The Hermite read at @p d, 0 unless its four taps (ages d − 1 … d + 2) have all been written.
	template <class V>
	[[nodiscard]] [[gnu::always_inline]] static V guarded_hermite(const delay::Line& line, V write_index, V d, V filled,
	                                                              V length) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		const V raw = delay::read_hermite<L>(line, write_index, d);
		const V di = trunc_nonnegative(d);
		const V ok = select(di >= V{2.f}, select(di + V{2.f} <= filled, V{1.f}, V{0.f}), V{0.f});
		return guarded(raw, ok, filled, length);
	}
};

} // namespace deluge::dsp::fp
