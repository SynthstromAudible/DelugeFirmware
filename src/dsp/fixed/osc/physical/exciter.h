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

#include "dsp/fixed/osc/physical/state.h"
#include <argon.hpp> // NEON, or SIMDe's stand-in for it on a host
#include <array>
#include <bit>
#include <cstdint>

/// @file
/// @brief The exciters: what sets a resonator going, worked out four samples at a time into a block of floats.
///
/// A strike or a pluck is over in a few milliseconds, after which it costs nothing: render() says there's nothing,
/// and the resonator runs its loop with no input. Only the sustained exciters (state.h) go on for the whole note.
namespace deluge::dsp::fixed::physical {

/// An exciter's settings for a block, worked out from its params (exciter_coeffs())
struct ExciterCoeffs {
	Exciter type;
	uint32_t length; ///< A strike's or pluck's length in samples
	float step;      ///< 1 / length: how far through it each sample goes
	/// Noise: a sample is let through when its random number's magnitude, Q31, is this or more. In bursts the test
	/// is made once per hold, on the hold's first sample, and passes the length of the hold. 0 lets all through
	uint32_t threshold;
	float pole;  ///< The colour lowpass's pole (0 lets everything through)
	float level; ///< The type's own level, so they come out about as loud as each other
	/// How many of the note's harmonics it reaches (its colour lowpass's corner, or a strike's main lobe). Two things
	/// read it. A string's comb takes it as how much of the comb's dip near 0 Hz it meets (part.cpp's comb_makeup()).
	/// The modes take it for their input weights, as how much of each mode's power their make-up counts (modal.h's
	/// modal_input_coeffs(), through part.cpp's cached_modal_coeffs())
	float bandwidth = 0.f;
	uint32_t increment = 0; ///< A pitched exciter's phase step per sample, UQ32: the note's
	/// How many steps a periodic exciter cuts its period into, crossfaded between two counts (pitched.h's steps_for())
	pitched::Steps steps{};
	float flip = 0.f; ///< The chance a pulse has its sign flipped
	/// Noise: how far its hold clock steps each sample, UQ32. A hold begins each time it wraps: a new value is taken
	/// and kept until the next, or in bursts the hold is let through or not. 0 takes a new value every sample,
	/// holding nothing
	uint32_t hold = 0;
	/// Noise: the most a hold's clock step may differ from hold, either way. Each hold draws its own step, so the
	/// holds vary in length. Under 2^31, under hold, and no more than what's left between hold and 2^32. 0 holds each
	/// for the same time
	uint32_t hold_jitter = 0;
	/// The most its output may reach, as a multiple of what other exciters' may (kExciterCeiling times its gain):
	/// over 1 for noise thinned to bursts, whose peaks go over that
	float ceiling = 1.f;
	/// Noise: whether threshold thins it a hold at a time, not a sample at a time. A hold that's let through is a
	/// burst of noise, every sample ±1, and one that isn't is silent
	bool bursts = false;
};

namespace exciter_internal {

/// The lowpass y += (1 − pole)(x − y), four samples at once: y = A·y_last + M·x, M lower triangular, its columns and
/// A worked out once a block (with the block's gain in M, so the output comes out at it)
struct Lowpass {
	Argon<float> decay;                 ///< pole^1 .. pole^4
	Argon<float> decay_far;             ///< pole^5 .. pole^8: the second vector of eight's, from the first's y_last
	std::array<Argon<float>, 4> column; ///< Column j: gain·(1 − pole)·pole^(k − j) in lane k ≥ j, 0 above
};

[[gnu::always_inline]] inline Lowpass lowpass(float pole, float gain) {
	const float g = (1.f - pole) * gain;
	const float p2 = pole * pole;
	const float p3 = p2 * pole;
	const float p4 = p2 * p2;
	return {
	    .decay = Argon<float>{pole, p2, p3, p4},
	    .decay_far = Argon<float>{pole, p2, p3, p4} * p4,
	    .column = {Argon<float>{g, g * pole, g * p2, g * p3}, Argon<float>{0.f, g, g * pole, g * p2},
	               Argon<float>{0.f, 0.f, g, g * pole}, Argon<float>{0.f, 0.f, 0.f, g}},
	};
}

/// M·x for four samples of @p x: everything of the lowpass that doesn't wait on its last output. In two sums, so
/// neither chain is long
[[gnu::always_inline]] inline Argon<float> feed(const Lowpass& l, Argon<float> x) {
	// (Multiply() by lane, where operator* would duplicate the lane into a vector first)
	const Argon<float> first = l.column[0].Multiply(x.GetLane<0>()).MultiplyAdd(l.column[1], x.GetLane<1>());
	const Argon<float> second = l.column[2].Multiply(x.GetLane<2>()).MultiplyAdd(l.column[3], x.GetLane<3>());
	return first + second;
}

/// Eight samples of the lowpass into @p at, from their two fed sums (feed()) and the last output before them, @p y.
/// Each vector takes y in one multiply-accumulate, the second through pole^5..8 (its own fed sum having the first's
/// lane 3 added through pole^1..4). Returns the eighth output, in every lane: the next eight's y
[[gnu::always_inline]] inline Argon<float> settle(const Lowpass& l, Argon<float> first, Argon<float> second,
                                                  Argon<float> y, float* at) {
	second = second.MultiplyAdd(l.decay, first.GetLane<3>());
	first.MultiplyAdd(l.decay, y).StoreTo(at);
	Argon<float> last = second.MultiplyAdd(l.decay_far, y);
	last.StoreTo(at + 4);
	return Argon<float>{last.GetLane<3>()};
}

/// The next four random numbers, one per lane: multiplicative generators (state · 69069 mod 2^32, period 2^30 from
/// an odd seed), whose top bits, all that's read, are good enough for noise. A multiply alone, where an LCG's add
/// would need its constant copied in for every multiply-accumulate. Each stream's a chain of the A9's slow 32-bit
/// multiplies, so a loop's two vectors have a stream each, and each loop makes the next one's noise
[[gnu::always_inline]] inline Argon<uint32_t> next(Argon<uint32_t>& state) {
	state = state * 69069u;
	return state;
}

/// Random numbers as floats, −1 to 1
[[gnu::always_inline]] inline Argon<float> bipolar(Argon<uint32_t> random) {
	return random.As<int32_t>().ConvertTo<float, 31>();
}

/// Noise through the lowpass into @p out, eight samples a loop, for @p n samples rounded up to 8.
///
/// Every kind of noise goes through the one loop, so it costs the same however it's set:
/// - @p threshold thins it to dust. A sample is let through only if its random number's size, Q31, is that or more,
///   so the clicks are full size. (The generator's top bits, which this reads, are its best.) 0 lets all through.
/// - It fades out in a straight line, by @p step a sample, from 1 at sample 0 down to 0. The block starts @p at
///   samples in. A step of 0 never fades.
/// - It's held: a clock steps on by @p hold a sample, and a sample takes the noise's new value only when the clock
///   wraps, keeping the last one taken until then. A hold of 0 takes every sample's, exactly as if nothing were held.
///   Within four samples the last value taken is carried along in two lane shifts, all in NEON.
/// - Its holds vary in length: each hold's clock steps by @p hold give or take up to @p jitter, by a random number
///   drawn as the hold begins and carried along as the held value is. The step changes from the next four samples.
/// - In @p bursts a hold keeps whether its first sample was let through, not that sample's value, and each of its
///   samples is then its own random number's sign, ±1, or 0: a burst of noise for as long as the hold, or silence.
///   It isn't faded.
///
/// Both vectors' noise and everything of their lowpass that doesn't wait on its last output come first. Then the
/// last output, y_last, comes in (settle()).
///
/// The loop runs whole eights, on past the block's end, and each stream moves on four numbers a loop. So what's
/// worked out past a block's end is dropped: a block that isn't whole eights leaves the next with different noise
/// than it would have had. It's noise either way. The lowpass, the hold clock and the held value do carry on from the
/// block's own last sample, so a hold is as long however the blocks fall.
[[gnu::always_inline]] inline void filtered(int32_t n, const Lowpass& colour, ExciterState& state, float* out,
                                            uint32_t threshold, float at, float step, uint32_t hold, uint32_t jitter,
                                            bool bursts) {
	Argon<float> y{state.lowpass};
	Argon<uint32_t> first_stream = Argon<uint32_t>::Load(&state.noise[0]);
	Argon<uint32_t> second_stream = Argon<uint32_t>::Load(&state.noise[4]);
	const Argon<int32_t> gate{static_cast<int32_t>(threshold)};
	const Argon<float> fade{step};
	Argon<float> position = Argon<float>{0.f, 1.f, 2.f, 3.f} + at;
	// The hold clock: the four samples' phases after each steps on, and whether each wrapped. A hold of 0 counts every
	// sample as wrapped
	const Argon<uint32_t> even_step{hold};
	const Argon<int32_t> most_jitter{static_cast<int32_t>(jitter)};
	const Argon<uint32_t> steps_on{1u, 2u, 3u, 4u};
	const Argon<uint32_t> every{hold == 0 ? 0xFFFFFFFFu : 0u};
	const Argon<uint32_t> all{0xFFFFFFFFu};
	Argon<uint32_t> clock{state.hold_phase};
	Argon<float> held{state.held};
	// In bursts what's held is whether the hold's through: all of a float's bits, or none. Between blocks it's kept
	// as the last sample, 0 if it wasn't
	const Argon<uint32_t> bursting{bursts ? 0xFFFFFFFFu : 0u};
	const Argon<uint32_t> sign_bit{0x80000000u};
	const Argon<uint32_t> one_bits{0x3F800000u}; // 1.f
	if (bursts) {
		held = Argon<uint32_t>{std::bit_cast<uint32_t>(state.held) != 0 ? 0xFFFFFFFFu : 0u}.As<float>();
	}
	// The hold in progress's draw, and its step: the hold's own, moved by that share of the jitter
	Argon<int32_t> drawn{state.hold_draw};
	Argon<uint32_t> clock_step = even_step + drawn.MultiplyFixedQMax(most_jitter).As<uint32_t>();
	// The last two fours' phases and draws, for the block's end
	Argon<uint32_t> first_phases = clock;
	Argon<uint32_t> second_phases = clock;
	Argon<int32_t> first_draws = drawn;
	Argon<int32_t> second_draws = drawn;
	// A stream's next four samples, thinned and faded, then held. Their phases and draws go to @p phases_out and
	// @p draws_out
	const auto noise = [&](Argon<uint32_t>& stream, Argon<uint32_t>& phases_out,
	                       Argon<int32_t>& draws_out) __attribute__((always_inline)) {
		const Argon<int32_t> random = next(stream).As<int32_t>();
		const auto through = random.Absolute() >= gate; // (an odd seed's numbers are odd: never −2^31)
		const Argon<float> level = Argon<float>{1.f}.MultiplySubtract(position, fade).Max(Argon<float>{0.f});
		position = position + Argon<float>{4.f};
		const Argon<float> sample = through.Select(random.ConvertTo<float, 31>(), Argon<float>{0.f}) * level;
		// What a hold takes: the sample, or in bursts whether it's through
		Argon<float> value = bursting.BitwiseSelect(Argon<uint32_t>{through.native()}.As<float>(), sample);
		Argon<uint32_t> phases =
		    clock + (clock_step * steps_on); // (not const: Argon's const GetLane() doesn't compile)
		clock = Argon<uint32_t>{phases.GetLane<3>()};
		// A lane whose clock didn't wrap keeps the value held before these four, unless a lane before it wrapped: then
		// it takes that one's, reaching back one lane, then two, to the last that did. The same for its hold's draw:
		// a lane that wrapped draws the random number two lanes along, not the one it holds
		Argon<uint32_t> taken = Argon<uint32_t>{(phases < clock_step).native()} | every;
		value = taken.BitwiseSelect(value, held);
		Argon<int32_t> draws = taken.BitwiseSelect(random.Extract<2>(random), drawn);
		const Argon<float> one_back = held.Extract<3>(value);
		value = taken.BitwiseSelect(value, one_back);
		draws = taken.BitwiseSelect(draws, drawn.Extract<3>(draws));
		taken = taken | all.Extract<3>(taken);
		const Argon<float> two_back = held.Extract<2>(value);
		value = taken.BitwiseSelect(value, two_back);
		draws = taken.BitwiseSelect(draws, drawn.Extract<2>(draws));
		held = Argon<float>{value.GetLane<3>()};
		drawn = Argon<int32_t>{draws.GetLane<3>()};
		clock_step = even_step + drawn.MultiplyFixedQMax(most_jitter).As<uint32_t>();
		phases_out = phases;
		draws_out = draws;
		// In bursts a sample whose hold is through is ±1, by its own random number's sign
		const Argon<uint32_t> full = (random.As<uint32_t>() & sign_bit) | one_bits;
		return bursting.BitwiseSelect((value.As<uint32_t>() & full).As<float>(), value);
	};
	// Each loop makes the next one's noise: a stream's a chain of the A9's slow 32-bit multiplies
	Argon<float> first_noise = noise(first_stream, first_phases, first_draws);
	Argon<float> second_noise = noise(second_stream, second_phases, second_draws);
	for (int32_t i = 0; i < n; i += 8) {
		const Argon<float> first = feed(colour, first_noise);
		const Argon<float> second = feed(colour, second_noise);
		if (i + 8 < n) {
			first_noise = noise(first_stream, first_phases, first_draws);
			second_noise = noise(second_stream, second_phases, second_draws);
		}
		y = settle(colour, first, second, y, out + i);
	}
	first_stream.StoreTo(&state.noise[0]);
	second_stream.StoreTo(&state.noise[4]);
	if (n > 0) {
		// The last loop's eight samples are still in its two fours: the block's last is among them, with the value
		// held at it, the clock after it and its hold's draw
		const uint32_t last = static_cast<uint32_t>(n - 1) % 8u;
		alignas(16) std::array<float, 8> values{};
		alignas(16) std::array<uint32_t, 8> phases{};
		alignas(16) std::array<int32_t, 8> draws{};
		first_noise.StoreTo(values.data());
		second_noise.StoreTo(values.data() + 4);
		first_phases.StoreTo(phases.data());
		second_phases.StoreTo(phases.data() + 4);
		first_draws.StoreTo(draws.data());
		second_draws.StoreTo(draws.data() + 4);
		state.held = values[last];
		state.hold_phase = phases[last];
		state.hold_draw = draws[last];
		state.lowpass = out[n - 1];
	}
}

/// filtered()'s lowpass without its noise: @p out through it in place, eight samples a loop, for @p n samples rounded
/// up to 8, carrying on from the block's own last sample
[[gnu::always_inline]] inline void lowpass_in_place(int32_t n, const Lowpass& colour, ExciterState& state, float* out) {
	Argon<float> y{state.lowpass};
	for (int32_t i = 0; i < n; i += 8) {
		const Argon<float> first = feed(colour, Argon<float>::Load(out + i));
		const Argon<float> second = feed(colour, Argon<float>::Load(out + i + 4));
		y = settle(colour, first, second, y, out + i);
	}
	if (n > 0) {
		state.lowpass = out[n - 1];
	}
}

} // namespace exciter_internal

/// Whether an exciter's output is soft-clipped (saturate()) before its resonator takes it in
inline constexpr bool kSaturateExciters = true;
/// The most an exciter's output may reach, as a multiple of its gain: a hard strike's pulse is twice it, a held
/// waveform at that gain peaks at it
inline constexpr float kExciterCeiling = 1.f;

/// Soft-clip @p n samples of @p out (rounded up to 4, which it must have room for) in place, so none goes past
/// @p ceiling: y = 1.5c·(u − u³/3), u = x / 1.5c held to ±1. Under 0.3 dB down at half the ceiling, 1.4 dB at it, and
/// smooth into it, so a hard strike stops getting louder and gets brighter instead. What comes out is then scaled by
/// @p after, in the same multiply: at 1, bit for bit as if it weren't
[[gnu::always_inline]] inline void saturate(float* out, int32_t n, float ceiling, float after = 1.f) {
	const Argon<float> scale{1.5f * ceiling};
	const Argon<float> over_scale = neon::reciprocal<2>(scale);
	const Argon<float> out_scale = scale * after;
	const Argon<float> one{1.f};
	const Argon<float> minus_one{-1.f};
	for (int32_t i = 0; i < n; i += 4) {
		const Argon<float> u = (Argon<float>::Load(out + i) * over_scale).Max(minus_one).Min(one);
		const Argon<float> cubic = (u * u).Multiply(1.f / 3.f);
		((u - (u * cubic)) * out_scale).StoreTo(out + i);
	}
}

/// Render @p n samples of the exciter into @p out (which must have room for that rounded up to 8), at @p gain.
/// Returns false, writing nothing, if there's nothing: a strike or pluck that's over.
///
/// The gain is the block's, not ramped across it: an exciter is sustained (sustained()) or over in milliseconds, where
/// a step a block can't be heard
[[gnu::always_inline]] inline bool render_exciter(const ExciterCoeffs& coeffs, float gain, int32_t n,
                                                  ExciterState& state, float* out) {
	using namespace exciter_internal;
	gain *= coeffs.level;
	const bool goes_on = sustained(coeffs.type);
	if (!goes_on && state.position >= coeffs.length) {
		return false;
	}
	if (coeffs.type == Exciter::STRIKE) {
		// 16·(u(1 − u))², u = position / length: one smooth hump, 0 once u reaches 1
		Argon<float> u = (Argon<float>{0.f, 1.f, 2.f, 3.f} + static_cast<float>(state.position)) * coeffs.step;
		const Argon<float> u_step{4.f * coeffs.step}; // (a vector: as a scalar it's loaded and duplicated every loop)
		for (int32_t i = 0; i < n; i += 4) {
			const Argon<float> clamped = u.Min(Argon<float>{1.f});
			const Argon<float> hump = clamped.MultiplySubtract(clamped, clamped); // u − u²
			((hump * hump) * (16.f * gain)).StoreTo(out + i);
			u = u + u_step;
		}
	}
	else if (coeffs.type == Exciter::PITCHED_NOISE) {
		pitched::render_periodic(n, coeffs.increment, coeffs.steps, pitched::kWaveforms[state.waveform], state.pitched,
		                         out);
		lowpass_in_place(n, lowpass(coeffs.pole, gain), state, out);
	}
	else if (coeffs.type == Exciter::PULSED) {
		pitched::render_pulses(n, coeffs.increment, coeffs.flip, state.pitched, out);
		lowpass_in_place(n, lowpass(coeffs.pole, gain), state, out);
	}
	else {
		// A pluck is noise fading out across its length, straight down to 0. Noise that goes on has a step of 0, so
		// it never fades: its threshold may thin it, to dust or to bursts, or it may be held. Wherever its position
		// has got to, that times a step of 0 is 0
		filtered(n, lowpass(coeffs.pole, gain), state, out, coeffs.threshold, static_cast<float>(state.position),
		         coeffs.step, coeffs.hold, coeffs.hold_jitter, coeffs.bursts);
	}
	if (goes_on) {
		return true;
	}
	state.position += static_cast<uint32_t>(n);
	if (state.position >= coeffs.length) {
		state.position = ExciterState::kOver; // so the next block needn't even work out its coefficients
	}
	return true;
}

} // namespace deluge::dsp::fixed::physical
