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

/// @file
/// @brief Strike: a delayed pulse that decays geometrically, with a pedestal while it waits, as a generator kernel.
export module deluge.dsp.fixed.envelope:strike;

import std.compat;
import deluge.dsp.core;

export namespace deluge::dsp::fixed {

/// @brief MI's Excitation: a trigger arms a pulse that fires @p delay samples later, jumping the magnitude by the
/// trigger's |level|, which then decays by a fixed ratio per sample; the output carries the level's sign. Q27, so a
/// pulse may reach 16 × full scale (the MI original drives its resonators with up to 8.4×).
/// @details Each step, in MI's order:
///
///     magnitude ← magnitude × ratio          (floored to a multiple of the resolution)
///     if pending: count down; on reaching 0, magnitude += |level|
///     y = ±magnitude (the level's sign) + (pedestal while still pending)
///
/// **Timing.** A trigger at offset k of the next block arms on sample k, so the pulse fires on sample k + delay (a
/// delay-0 pulse on the trigger's own sample) and the pedestal covers samples k to k + delay − 1. Before sample k
/// nothing changes: a pulse pending from an earlier trigger still fires if it is due, and the output keeps the old
/// level's sign. Two triggers may wait at once, so a flam inside one block keeps both hits; a third replaces the later
/// of the two. Arming replaces a pulse still pending but keeps the magnitude, so a retrigger adds to the tail as
/// MI's does. @ref samples_until_fire lets an owner split a block where the pending gate ends.
///
/// **Truncation.** MI's code holds the magnitude in 16-bit units and truncates each step, which makes a slow decay's
/// quiet tail fall linearly and sooner than an exponential (at MI's decay 4093 from a level of 0.5, −40 dB comes
/// about a third early). Dropping 12 low bits after each decay (Q27 down to MI's 2^-15 step) reproduces that; 0
/// keeps the full Q27 precision.
struct Strike {
	using value_type = Q<27>; ///< A sample, ±16.
	using step_type = Q<27>;  ///< A sample: one step per sample.

	/// @brief What the owner sets.
	struct Settings {
		f32 delay_s = 0.F;         ///< From the trigger's sample to the pulse, in seconds; rounded to samples.
		f32 decay_tau_s = 0.F;     ///< The decay's time constant in seconds; 0 decays to nothing in one sample.
		Q<27> pedestal{};          ///< Added to the output while a pulse is pending, after the trigger's sample.
		uint8_t truncate_bits = 0; ///< Low bits the magnitude drops after each decay, 0 to 26: 12 is MI's word.
		f32 sample_rate = 44100.F; ///< In Hz.
	};

	/// @brief What a step reads.
	struct Coefficients {
		uint32_t delay = 0;    ///< In samples.
		Q<31> ratio{};         ///< exp(−1/(τ·fs)), 0 when τ is 0.
		Q<27> pedestal{};      ///< As set.
		int truncate_bits = 0; ///< As set, held to 0 to 26.
	};

	/// @brief A trigger waiting for its sample.
	struct Waiting {
		uint32_t in = 0;   ///< Samples until it arms, counting its own: 0 when the slot is empty.
		int32_t armed = 0; ///< The countdown it sets: its delay + 1.
		Q<27> level{};     ///< The level it sets.
	};

	/// @brief The pulse's state. State{} is idle and silent.
	struct State {
		Waiting first{};       ///< The earlier waiting trigger.
		Waiting second{};      ///< The later one, if any.
		int32_t countdown = 0; ///< Samples until the pulse, counting the firing one: 0 when none is pending.
		Q<27> level{};         ///< The last armed trigger's level: its sign is the output's.
		Q<27> magnitude{};     ///< The decaying magnitude, never negative.
	};

	/// @brief The coefficients for @p s at its sample rate. The ratio is computed in double, so a time constant that
	/// came from a 12-bit ratio (MI's d/4096) gives that ratio back to within a few Q31 LSBs.
	[[nodiscard]] static constexpr Coefficients coefficients(const Settings& s) {
		const auto fs = static_cast<double>(s.sample_rate);
		const auto tau = static_cast<double>(s.decay_tau_s);
		const double ratio = tau > 0.0 ? std::exp(-1.0 / (tau * fs)) : 0.0;
		const auto delay = static_cast<uint32_t>(std::lround(std::fmax(0.0, static_cast<double>(s.delay_s) * fs)));
		// Boundary: the ratio rounds from double, not through from_float_round's float, whose 24-bit mantissa puts a
		// ratio near 1 up to 128 Q31 LSBs off (measured: a 43-LSB drift over MI's decay 4095).
		const auto ratio_raw = static_cast<int32_t>(std::fmin(std::round(ratio * 2147483648.0), 2147483647.0));
		return {.delay = delay,
		        .ratio = Q<31>::from_raw(ratio_raw),
		        .pedestal = s.pedestal,
		        .truncate_bits = s.truncate_bits < 27 ? s.truncate_bits : 26};
	}

	/// @brief Trigger a pulse of @p level on sample @p offset of the next block.
	/// @param offset The trigger's sample within the next block; later offsets carry over into later blocks.
	/// @param level The pulse's height and sign, Q27.
	static constexpr void trigger_at(const Coefficients& c, State& s, uint32_t offset, Q<27> level) {
		const Waiting w{.in = offset + 1U, .armed = static_cast<int32_t>(c.delay) + 1, .level = level};
		if (s.first.in == 0 || s.first.in == w.in) {
			s.first = w;
		}
		else if (w.in < s.first.in) {
			s.second = s.first;
			s.first = w;
		}
		else {
			s.second = w;
		}
	}

	/// @brief Samples from the next one until a pulse fires (0: it fires on the next sample), or none when nothing is
	/// pending or waiting.
	/// @details Walks the pending pulse and the waiting triggers in the order they arm: a trigger that arms before the
	/// pulse ahead of it fires replaces that pulse, so the answer is the first pulse that fires before the next arm.
	[[nodiscard]] static constexpr std::optional<uint32_t> samples_until_fire(const State& s) {
		std::optional<uint32_t> fire;
		if (s.countdown > 0) {
			fire = static_cast<uint32_t>(s.countdown - 1);
		}
		for (const Waiting* w : {&s.first, &s.second}) {
			if (w->in == 0) {
				break;
			}
			const uint32_t arms_at = w->in - 1U;
			if (fire && *fire < arms_at) {
				return fire;
			}
			fire = arms_at + static_cast<uint32_t>(w->armed - 1);
		}
		return fire;
	}

	/// @brief Whether a pulse is armed and has not fired: MI's `!done()`, read after the step.
	[[nodiscard]] static constexpr bool pending(const State& s) { return s.countdown > 0; }

	/// @brief One sample.
	[[nodiscard]] [[gnu::always_inline]] static constexpr Q<27> step(const Coefficients& c, const EmptyBlock& /*b*/,
	                                                                 State& s) {
		if (s.first.in > 0) {
			--s.first.in;
			s.second.in -= s.second.in > 0 ? 1U : 0U;
			if (s.first.in == 0) {
				s.countdown = s.first.armed;
				s.level = s.first.level;
				s.first = s.second;
				s.second = {};
			}
		}
		// magnitude ≥ 0 and ratio < 1, so the doubled high word never saturates; it floors, as MI's >> 12 does,
		// and so does dropping the low bits.
		const Q<27> decayed = mul_doubling_sat(s.magnitude, c.ratio);
		s.magnitude = scale_shl_wrap(scale_shr_floor(decayed, c.truncate_bits), c.truncate_bits);
		const bool negative = s.level < Q<27>{};
		if (s.countdown > 0) {
			--s.countdown;
			if (s.countdown == 0) {
				s.magnitude = add_sat(s.magnitude, negative ? neg_sat(s.level) : s.level);
			}
		}
		const Q<27> y = negative ? neg_sat(s.magnitude) : s.magnitude;
		return s.countdown > 0 ? add_sat(y, c.pedestal) : y;
	}
};

static_assert(generator_kernel<Strike>);
static_assert(!std::is_polymorphic_v<Strike>);

} // namespace deluge::dsp::fixed
