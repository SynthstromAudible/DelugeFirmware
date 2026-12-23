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

#include "dsp/fixed/osc/physical/common.h"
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
	/// modal_input_coeffs(), through part.cpp's update_modal_coeffs())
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
	/// Noise: whether threshold thins it a hold at a time, not a sample at a time. A hold that's let through is a
	/// burst of noise, every sample ±1, and one that isn't is silent
	bool bursts = false;
	/// A periodic exciter: its make-up for its own resonator (part.cpp's sustain_makeup())
	float sustain = 1.f;
	/// What it's scaled by once it's been soft-clipped: its sustain make-up, and a pulse train's level for its rate
	float after = 1.f;
};

namespace exciter_internal {

/// The next four random numbers, one per lane: multiplicative generators (state · 69069 mod 2^32, period 2^30 from
/// an odd seed), whose top bits, all that's read, are good enough for noise. A multiply alone, where an LCG's add
/// would need its constant copied in for every multiply-accumulate. Each stream's a chain of the A9's slow 32-bit
/// multiplies, so a loop's two vectors have a stream each
[[gnu::always_inline]] inline Argon<uint32_t> next(Argon<uint32_t>& state) {
	state = state * 69069u;
	return state;
}

/// Random numbers as floats, −1 to 1
[[gnu::always_inline]] inline Argon<float> bipolar(Argon<uint32_t> random) {
	return random.As<int32_t>().ConvertTo<float, 31>();
}

/// Sustained noise into @p out, eight samples a loop, for @p n samples rounded up to 8. It isn't through its lowpass
/// yet: that's a loop of its own (lowpass_in_place()), so neither runs out of registers. It's all in 16 bits, plenty
/// for noise, until it's stored as floats.
///
/// Every kind of noise goes through the one loop, so it costs the same however it's set:
/// - It's held: a clock steps on by @p hold a sample, and a sample takes its own random number only when the clock
///   wraps, keeping the last one taken until then. Within eight samples the last one taken is carried along in three
///   lane shifts. A hold of 0 passes every sample.
/// - Its holds vary in length: each hold's clock steps by @p hold +- up to @p jitter by the lower bits of
///   the hold's random number. The step changes from the next eight samples.
/// - @p threshold thins it. A hold is let through only if its random number's size, Q31, is that or more. 0 lets all
///   through.
/// - A hold that's let through is its random number as a float, −1 to 1. In @p bursts each of its samples is its own
///   random number's sign instead, ±1: a burst of noise for as long as the hold.
///
/// The loop runs whole eights, on past the block's end, and its generator moves on once a loop. So what's worked out
/// past a block's end is dropped: a block that isn't whole eights leaves the next with different noise than it would
/// have had. It's noise either way. The hold clock and the held number do carry on from the block's own last sample,
/// so a hold is as long however the blocks fall.
[[gnu::noinline]] inline void held_noise(int32_t n, ExciterState& state, float* out, uint32_t threshold, uint32_t hold,
                                         uint32_t jitter, bool bursts) {
	if (n <= 0) {
		return;
	}
	Argon<uint32_t> stream = Argon<uint32_t>::Load(&state.noise[0]);
	const Argon<int16_t> gate{static_cast<int16_t>(threshold >> 16)};
	// The hold clock. A hold of 0 is run as the longest step, 2^16 − 1, from the middle of the clock, which wraps at
	// every sample of a block: it needs no case of its own. The phase kept between blocks is left alone then
	const bool holds = hold != 0;
	const uint32_t rounded = std::min<uint32_t>(((hold >> 15) + 1) >> 1, 0xFFFFu);
	const Argon<uint16_t> even_step{static_cast<uint16_t>(holds ? rounded : 0xFFFFu)};
	const Argon<int16_t> most_jitter{static_cast<int16_t>(jitter >> 16)};
	const Argon<uint16_t> steps_on{1, 2, 3, 4, 5, 6, 7, 8};
	Argon<uint16_t> clock{static_cast<uint16_t>(holds ? state.hold_phase >> 16 : 0x8000u)};
	Argon<int16_t> held{static_cast<int16_t>(state.held)};
	// In bursts a sample is its own random number, shifted up until it saturates: ±1 by its sign. Otherwise it's the
	// held number, shifted by 0
	const Argon<uint16_t> bursting{static_cast<uint16_t>(bursts ? 0xFFFFu : 0u)};
	const Argon<int16_t> to_full{static_cast<int16_t>(bursts ? 15 : 0)};
	Argon<uint16_t> phases{0};
	Argon<int16_t> number{0};
	for (const float* const end = out + n; out < end; out += 8) {
		// Eight random numbers from four: each one's top half, and its bottom half mixed with that, as a generator's
		// bottom bits soon repeat
		const Argon<uint32_t> four = next(stream);
		const Argon<int16_t> random = (four ^ (four >> 16)).As<int16_t>();
		// A hold's step is the even one, moved by a share of the jitter: its number's low byte, as Q15. The sample's
		// size is in its top bits, so a hold's length doesn't follow its value
		const Argon<uint16_t> step =
		    even_step + held.ShiftLeft(8).MultiplyFixedQMax(most_jitter).template As<uint16_t>();
		phases = clock.MultiplyAdd(step, steps_on);
		clock = Argon<uint16_t>{vdupq_lane_u16(vget_high_u16(phases), 3)};
		// A lane whose clock didn't wrap keeps the number held before these eight, unless a lane before it wrapped:
		// then it takes that one's, reaching back one lane, then two, then four, to the last that did
		Argon<uint16_t> taken{(phases < step).native()};
		number = taken.BitwiseSelect(random, held);
		number = taken.BitwiseSelect(number, held.template Extract<7>(number));
		// (The first lanes are marked by the last ones' wraps here. It makes no difference: unwrapped, they already
		// have the held number, which is all they would be given)
		taken = taken | taken.template Extract<7>(taken);
		number = taken.BitwiseSelect(number, held.template Extract<6>(number));
		taken = taken | taken.template Extract<6>(taken);
		number = taken.BitwiseSelect(number, held.template Extract<4>(number));
		held = Argon<int16_t>{vdupq_lane_s16(vget_high_s16(number), 3)};
		const Argon<uint16_t> through{vcgeq_s16(vqabsq_s16(number), gate)};
		const Argon<int16_t> source = bursting.BitwiseSelect(random, number).ShiftLeftSaturate(to_full);
		const Argon<int16_t> samples = (source.template As<uint16_t>() & through).template As<int16_t>();
		Argon<int32_t>{vmovl_s16(vget_low_s16(samples))}.ConvertTo<float, 15>().StoreTo(out);
		Argon<int32_t>{vmovl_s16(vget_high_s16(samples))}.ConvertTo<float, 15>().StoreTo(out + 4);
	}
	stream.StoreTo(&state.noise[0]);
	// The block's last sample is among the last eight
	alignas(16) std::array<uint16_t, 8> last_phases;
	alignas(16) std::array<int16_t, 8> numbers;
	phases.StoreTo(last_phases.data());
	number.StoreTo(numbers.data());
	const uint32_t last = static_cast<uint32_t>(n - 1) % 8u;
	state.held = numbers[last];
	state.hold_phase = holds ? static_cast<uint32_t>(last_phases[last]) << 16 : state.hold_phase;
}

/// A pluck's noise into @p out, eight samples a loop, for @p n samples rounded up to 8, not yet through its lowpass
/// (lowpass_in_place()). It fades out in a straight line, by @p step a sample, from 1 at sample 0 down to 0. The
/// block starts @p at samples in. A pluck is never held or thinned, so it has a loop of its own. As in held_noise(),
/// what's worked out past the block's end is dropped
[[gnu::always_inline]] inline void fading_noise(int32_t n, ExciterState& state, float* out, float at, float step) {
	Argon<uint32_t> first_stream = Argon<uint32_t>::Load(&state.noise[0]);
	Argon<uint32_t> second_stream = Argon<uint32_t>::Load(&state.noise[4]);
	const Argon<float> fade{step};
	Argon<float> position = Argon<float>{0.f, 1.f, 2.f, 3.f} + at;
	const auto four = [&](Argon<uint32_t>& stream) __attribute__((always_inline)) {
		const Argon<float> level = Argon<float>{1.f}.MultiplySubtract(position, fade).Max(Argon<float>{0.f});
		position = position + Argon<float>{4.f};
		return bipolar(next(stream)) * level;
	};
	for (int32_t i = 0; i < n; i += 8) {
		four(first_stream).StoreTo(out + i);
		four(second_stream).StoreTo(out + i + 4);
	}
	first_stream.StoreTo(&state.noise[0]);
	second_stream.StoreTo(&state.noise[4]);
}

/// The soft clip of an exciter's output, so none goes past its ceiling c: y = 1.5c·(u − u³/3), u = x / 1.5c held to
/// ±1. Under 0.3 dB down at half the ceiling, 1.4 dB at it, and smooth into it, so a hard strike stops getting louder
/// and gets brighter instead
///
/// That's c·u·(3 − u²)/2, and (3 − a·b)/2 is a single NEON instruction, there for square roots (VRSQRTS)
struct SoftClip {
	float over;       ///< What turns x into u: 1 / 1.5c
	Argon<float> out; ///< c

	[[gnu::always_inline]] explicit SoftClip(float ceiling) : over{reciprocal_lane(1.5f * ceiling)}, out{ceiling} {}
	/// Four samples of u to four of y
	[[gnu::always_inline]] Argon<float> operator()(Argon<float> u) const {
		// (Held to ±1 by going to Q31 and back, which saturates and needs no register for either)
		const Argon<float> held = u.ConvertTo<int32_t, 31>().ConvertTo<float, 31>();
		return (held * out) * neon::reciprocal_sqrt_step(held, held);
	}
};

/// The colour lowpass, y = g·x + p·y₋₁ with p the @p pole and g its (1 − p) times @p gain: @p out through it in place,
/// eight samples a loop, for @p n samples rounded up to 8. It carries on from the block's own last sample.
///
/// Four samples at once can't each wait on the one before, so it's split into three steps that don't:
/// a = g·x + p·(g·x)₋₁, then b = a + p²·a₋₂, then y = b + p⁴·y₋₄. Together they're the same filter.
///
/// Each pass finishes one eight while it starts the next, as each step waits on the last: one eight on its own would
/// leave the A9 idle
[[gnu::always_inline]] inline void lowpass_in_place(int32_t n, float pole, float gain, ExciterState& state,
                                                    float* out) {
	if (n <= 0) {
		return;
	}
	const float squared = pole * pole;
	const ArgonHalf<float> first_powers{pole, squared};
	const ArgonHalf<float> rest{squared * squared, (1.f - pole) * gain};
	// What's come of eight samples after the first step, and the last four of what went into it
	struct Started {
		Argon<float> first;
		Argon<float> second;
		Argon<float> input;
	};
	const auto start = [&](Argon<float> x1, Argon<float> x2, Argon<float> before) __attribute__((always_inline)) {
		return Started{.first = multiply_add_lane<0>(x1, before.Extract<3>(x1), first_powers),
		               .second = multiply_add_lane<0>(x2, x1.Extract<3>(x2), first_powers),
		               .input = x2};
	};
	const auto scaled = [&](const float* from)
	                        __attribute__((always_inline)) { return multiply_lane<1>(Argon<float>::Load(from), rest); };
	const Argon<float> zero{0.f};
	Argon<float> before = zero; // the last four after the first step
	Argon<float> y = zero;      // the last four out
	// Nothing's kept of the steps between blocks but the last output: it comes in with the first sample, which is all
	// it takes
	Started eight =
	    start(scaled(out) + (Argon<float>{1.f, 0.f, 0.f, 0.f} * (pole * state.lowpass)), scaled(out + 4), zero);
	const auto finish = [&](float* to) __attribute__((always_inline)) {
		const Argon<float> b1 = multiply_add_lane<1>(eight.first, before.Extract<2>(eight.first), first_powers);
		const Argon<float> b2 = multiply_add_lane<1>(eight.second, eight.first.Extract<2>(eight.second), first_powers);
		const Argon<float> y1 = multiply_add_lane<0>(b1, y, rest);
		y = multiply_add_lane<0>(b2, y1, rest);
		before = eight.second;
		y1.StoreTo(to);
		y.StoreTo(to + 4);
	};
	float* at = out;
	for (int32_t left = n - 8; left > 0; left -= 8) {
		const Started next = start(scaled(at + 8), scaled(at + 12), eight.input);
		finish(at);
		eight = next;
		at += 8;
	}
	finish(at);
	state.lowpass = out[n - 1];
}

} // namespace exciter_internal

/// Whether an exciter's output is soft-clipped (SoftClip) before its resonator takes it in
inline constexpr bool kSaturateExciters = true;
/// The most an exciter's output may reach, as a multiple of its gain: a hard strike's pulse is twice it, a held
/// waveform at that gain peaks at it
inline constexpr float kExciterCeiling = 1.f;

/// Soft-clip @p n samples of @p out (rounded up to 8, which it must have room for) in place, to @p ceiling (SoftClip)
[[gnu::always_inline]] inline void saturate(float* out, int32_t n, float ceiling) {
	const exciter_internal::SoftClip clip{ceiling};
	const Argon<float> over{clip.over};
	for (int32_t i = 0; i < n; i += 8) {
		const Argon<float> first = clip(Argon<float>::Load(out + i) * over);
		const Argon<float> second = clip(Argon<float>::Load(out + i + 4) * over);
		first.StoreTo(out + i);
		second.StoreTo(out + i + 4);
	}
}

/// Render @p n samples of the exciter into @p out (which must have room for that rounded up to 8), at @p gain, and if
/// @p kMakeUp scale it by its make-up (ExciterCoeffs::after) and soft-clip a strike or a pluck to its ceiling. Returns
/// false, writing nothing, if there's nothing: a strike or pluck that's over.
///
/// A sustained exciter isn't clipped. Its level leaves its peaks well under the ceiling, where the clip would change
/// it by a small fraction of a dB.
///
/// The gain is the block's, not ramped across it: an exciter is sustained (sustained()) or over in milliseconds, where
/// a step a block can't be heard
template <bool kMakeUp = kSaturateExciters>
[[gnu::always_inline]] inline bool render_exciter(const ExciterCoeffs& coeffs, float gain, int32_t n,
                                                  ExciterState& state, float* out) {
	using namespace exciter_internal;
	const float ceiling = kExciterCeiling * gain;
	gain *= coeffs.level;
	const bool goes_on = sustained(coeffs.type);
	if (!goes_on && state.position >= coeffs.length) {
		return false;
	}
	if (coeffs.type == Exciter::STRIKE) {
		// 16·(u(1 − u))², u = position / length: one smooth hump, 0 once u reaches 1
		Argon<float> u = (Argon<float>{0.f, 1.f, 2.f, 3.f} + static_cast<float>(state.position)) * coeffs.step;
		const Argon<float> u_step{4.f * coeffs.step}; // (a vector: as a scalar it's loaded and duplicated every loop)
		const int32_t whole_eights = (n + 7) & ~7;    // as saturate() reads
		for (int32_t i = 0; i < whole_eights; i += 4) {
			const Argon<float> clamped = u.Min(Argon<float>{1.f});
			const Argon<float> hump = clamped.MultiplySubtract(clamped, clamped); // u − u²
			((hump * hump) * (16.f * gain)).StoreTo(out + i);
			u = u + u_step;
		}
	}
	else {
		// The rest are made without the gain, then go through the colour lowpass, which has it
		if (coeffs.type == Exciter::PITCHED_NOISE) {
			pitched::render_periodic(n, coeffs.increment, coeffs.steps, pitched::kWaveforms[state.waveform],
			                         state.pitched, out);
		}
		else if (coeffs.type == Exciter::PULSED) {
			pitched::render_pulses(n, coeffs.increment, coeffs.flip, state.pitched, out);
		}
		else if (coeffs.type == Exciter::PLUCK) {
			// Noise fading out across its length, straight down to 0
			fading_noise(n, state, out, static_cast<float>(state.position), coeffs.step);
		}
		else {
			// Noise that goes on: its threshold may thin it, to dust or to bursts, or it may be held
			held_noise(n, state, out, coeffs.threshold, coeffs.hold, coeffs.hold_jitter, coeffs.bursts);
		}
		lowpass_in_place(n, coeffs.pole, kMakeUp ? gain * coeffs.after : gain, state, out);
	}
	if constexpr (kMakeUp) {
		if (!goes_on) {
			saturate(out, n, ceiling);
		}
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
