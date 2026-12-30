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
#include <algorithm>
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

/// Sustained noise that's neither held nor in bursts into @p out: what held_noise() makes with a hold of 0, bit for
/// bit. It's all there is to do from timbre 0 down till its clicks turn to bursts
[[gnu::noinline, PHYSICAL_NO_REORDER]] inline void plain_noise(int32_t n, ExciterState& state, float* out,
                                                               uint32_t threshold) {
	if (n <= 0) {
		return;
	}
	// Eight from a draw of four, as held_noise() takes them. A loop makes sixteen from two draws, each the one two
	// before it moved two on, so neither waits on the other
	Argon<uint32_t> first = Argon<uint32_t>::Load(&state.noise[0]) * 69069u;
	Argon<uint32_t> second = first * 69069u;
	const Argon<uint32_t> two_on{69069u * 69069u};
	const Argon<int16_t> gate{static_cast<int16_t>(threshold >> 16)};
	const auto eight_of = [](Argon<uint32_t> four)
	                          __attribute__((always_inline)) { return (four ^ (four >> 16)).As<int16_t>(); };
	const auto through = [&](Argon<int16_t> random) __attribute__((always_inline)) {
		return Argon<uint16_t>{vcgeq_s16(vqabsq_s16(random), gate)};
	};
	const auto pass = [](Argon<int16_t> random, Argon<uint16_t> mask)
	                      __attribute__((always_inline)) { return (random.As<uint16_t>() & mask).As<int16_t>(); };
	Argon<uint32_t> last = first;
	Argon<int16_t> random = eight_of(first);
	int32_t left = n;
	for (; left > 8; left -= 16, out += 16) {
		const Argon<uint16_t> through1 = through(random);
		const Argon<int16_t> random2 = eight_of(second);
		const Argon<uint16_t> through2 = through(random2);
		first = first * two_on;
		const Argon<int16_t> samples1 = pass(random, through1);
		const Argon<int16_t> samples2 = pass(random2, through2);
		last = second;
		const Argon<int32_t> wide1 = samples1.GetLow().Widen();
		const Argon<int32_t> wide2 = samples1.GetHigh().Widen();
		const Argon<int32_t> wide3 = samples2.GetLow().Widen();
		const Argon<int32_t> wide4 = samples2.GetHigh().Widen();
		second = second * two_on;
		const Argon<float> out1 = wide1.ConvertTo<float, 15>();
		const Argon<float> out2 = wide2.ConvertTo<float, 15>();
		const Argon<float> out3 = wide3.ConvertTo<float, 15>();
		const Argon<float> out4 = wide4.ConvertTo<float, 15>();
		random = left > 16 ? eight_of(first) : random2; // (the last eight's, once there are no more)
		out1.StoreTo(out);
		out2.StoreTo(out + 4);
		out3.StoreTo(out + 8);
		out4.StoreTo(out + 12);
	}
	if (left > 0) {
		last = first;
		const Argon<int16_t> samples = pass(random, through(random));
		samples.GetLow().Widen().ConvertTo<float, 15>().StoreTo(out);
		samples.GetHigh().Widen().ConvertTo<float, 15>().StoreTo(out + 4);
	}
	last.StoreTo(&state.noise[0]);
	alignas(16) std::array<int16_t, 8> numbers;
	random.StoreTo(numbers.data());
	state.held = numbers[static_cast<uint32_t>(n - 1) % 8u];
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
		number = taken.BitwiseSelect(number, held.Extract<7>(number));
		// (The first lanes are marked by the last ones' wraps here. It makes no difference: unwrapped, they already
		// have the held number, which is all they would be given)
		taken = taken | taken.template Extract<7>(taken);
		number = taken.BitwiseSelect(number, held.Extract<6>(number));
		taken = taken | taken.template Extract<6>(taken);
		number = taken.BitwiseSelect(number, held.Extract<4>(number));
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
[[gnu::noinline, PHYSICAL_NO_REORDER]] inline void fading_noise(int32_t n, ExciterState& state, float* out, float at,
                                                                float step) {
	Argon<uint32_t> first_stream = Argon<uint32_t>::Load(&state.noise[0]);
	Argon<uint32_t> second_stream = Argon<uint32_t>::Load(&state.noise[4]);
	const Argon<uint32_t> multiplier{69069u};
	const Argon<float> zero{0.f};
	const Argon<float> down{4.f * step};
	Argon<float> first_level = Argon<float>{1.f - (at * step)} - (Argon<float>{0.f, 1.f, 2.f, 3.f} * step);
	Argon<float> second_level = first_level - down;
	first_stream = first_stream * multiplier;
	second_stream = second_stream * multiplier;
	Argon<uint32_t> first_last = first_stream;
	Argon<uint32_t> second_last = second_stream;
	for (const float* const end = out + n; out < end; out += 8) {
		first_last = first_stream;
		second_last = second_stream;
		const Argon<float> first = bipolar(first_stream);
		const Argon<float> second = bipolar(second_stream);
		const Argon<float> first_held = first_level.Max(zero);
		const Argon<float> second_held = second_level.Max(zero);
		first_level = second_level - down;
		const Argon<float> first_out = first * first_held;
		const Argon<float> second_out = second * second_held;
		first_stream = first_stream * multiplier;
		second_stream = second_stream * multiplier;
		first_out.StoreTo(out);
		second_out.StoreTo(out + 4);
		second_level = first_level - down;
	}
	first_last.StoreTo(&state.noise[0]);
	second_last.StoreTo(&state.noise[4]);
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
/// sixteen samples a loop, for @p n samples rounded up to 4. It carries on from the block's own last sample.
///
/// Four samples at once can't each wait on the one before, so it's split into three steps that don't:
/// a = g·x + p·(g·x)₋₁, then b = a + p²·a₋₂, then y = b + p⁴·y₋₄. Together they're the same filter.
///
/// It starts afresh from the last output every sixteen samples, which comes in with their first. The four fours take
/// each step together, as each waits on the last, and the last step's in two: c = b + p⁴·b₋₄, then y = c + p⁸·y₋₈.
/// Anything but a multiply-accumulate waits behind one, so they're kept together (common.h's PHYSICAL_NO_REORDER), and
/// ordered so each is added to where it is, with nothing copied
[[gnu::noinline, PHYSICAL_NO_REORDER]] inline void lowpass_in_place(int32_t n, float pole, float gain,
                                                                    ExciterState& state, float* out) {
	if (n <= 0) {
		return;
	}
	const float squared = pole * pole;
	const float fourth = squared * squared;
	const ArgonHalf<float> p_p2{pole, squared};
	const ArgonHalf<float> p4_p8{fourth, fourth * fourth};
	const Argon<float> input_gain{(1.f - pole) * gain};
	const Argon<float> zero{0.f};
	const Argon<float> to_first{pole, 0.f, 0.f, 0.f};
	const float* const block = out;
	ArgonHalf<float> last{state.lowpass}; // the last output, in its last lane
	int32_t left = n;
	for (; left > 8; left -= 16, out += 16) {
		Argon<float> y1 = Argon<float>::Load(out);
		Argon<float> y2 = Argon<float>::Load(out + 4);
		Argon<float> y3 = Argon<float>::Load(out + 8);
		Argon<float> y4 = Argon<float>::Load(out + 12);
		y1 = y1 * input_gain;
		y2 = y2 * input_gain;
		y3 = y3 * input_gain;
		y4 = y4 * input_gain;
		y1 = multiply_add_lane<1>(y1, to_first, last);
		const Argon<float> x3 = y2.Extract<3>(y3);
		const Argon<float> x4 = y3.Extract<3>(y4);
		const Argon<float> x2 = y1.Extract<3>(y2);
		const Argon<float> x1 = zero.Extract<3>(y1);
		y3 = multiply_add_lane<0>(y3, x3, p_p2);
		y4 = multiply_add_lane<0>(y4, x4, p_p2);
		y2 = multiply_add_lane<0>(y2, x2, p_p2);
		y1 = multiply_add_lane<0>(y1, x1, p_p2);
		const Argon<float> a3 = y2.Extract<2>(y3);
		const Argon<float> a4 = y3.Extract<2>(y4);
		const Argon<float> a2 = y1.Extract<2>(y2);
		const Argon<float> a1 = zero.Extract<2>(y1);
		y3 = multiply_add_lane<1>(y3, a3, p_p2);
		y4 = multiply_add_lane<1>(y4, a4, p_p2);
		y2 = multiply_add_lane<1>(y2, a2, p_p2);
		y1 = multiply_add_lane<1>(y1, a1, p_p2);
		y4 = multiply_add_lane<0>(y4, y3, p4_p8);
		y3 = multiply_add_lane<0>(y3, y2, p4_p8);
		y2 = multiply_add_lane<0>(y2, y1, p4_p8);
		y1.StoreTo(out);
		y3 = multiply_add_lane<1>(y3, y1, p4_p8);
		y4 = multiply_add_lane<1>(y4, y2, p4_p8);
		y2.StoreTo(out + 4);
		y3.StoreTo(out + 8);
		y4.StoreTo(out + 12);
		last = y4.GetHigh();
	}
	for (; left > 0; left -= 4, out += 4) {
		Argon<float> y = Argon<float>::Load(out) * input_gain;
		y = multiply_add_lane<1>(y, to_first, last);
		y = multiply_add_lane<0>(y, zero.Extract<3>(y), p_p2);
		y = multiply_add_lane<1>(y, zero.Extract<2>(y), p_p2);
		y.StoreTo(out);
		last = y.GetHigh();
	}
	state.lowpass = block[n - 1];
}

} // namespace exciter_internal

/// Whether an exciter's output is soft-clipped (SoftClip) before its resonator takes it in
inline constexpr bool kSaturateExciters = true;
/// The most an exciter's output may reach, as a multiple of its gain: a hard strike's pulse is twice it, a held
/// waveform at that gain peaks at it
inline constexpr float kExciterCeiling = 1.f;

/// Soft-clip @p n samples of @p out (rounded up to 4, which it must have room for) in place, to @p ceiling (SoftClip).
/// They come in already times SoftClip::over
[[gnu::noinline, PHYSICAL_NO_REORDER]] inline void saturate(float* out, int32_t n, float ceiling) {
	const Argon<float> top{ceiling};
	const auto held = [](Argon<float> u) __attribute__((always_inline)) { return u.ConvertTo<int32_t, 31>(); };
	const auto to_float = [](Argon<int32_t> q31) __attribute__((always_inline)) { return q31.ConvertTo<float, 31>(); };
	// SoftClip's sums, sixteen at a time, as each waits on the last
	int32_t left = n;
	for (; left >= 16; left -= 16, out += 16) {
		const Argon<float> in1 = Argon<float>::Load(out);
		const Argon<float> in2 = Argon<float>::Load(out + 4);
		const Argon<float> in3 = Argon<float>::Load(out + 8);
		const Argon<float> in4 = Argon<float>::Load(out + 12);
		const Argon<int32_t> held1 = held(in1);
		const Argon<int32_t> held2 = held(in2);
		const Argon<int32_t> held3 = held(in3);
		const Argon<int32_t> held4 = held(in4);
		const Argon<float> u1 = to_float(held1);
		const Argon<float> u2 = to_float(held2);
		const Argon<float> u3 = to_float(held3);
		const Argon<float> u4 = to_float(held4);
		const Argon<float> scaled1 = u1 * top;
		const Argon<float> scaled2 = u2 * top;
		const Argon<float> scaled3 = u3 * top;
		const Argon<float> scaled4 = u4 * top;
		const Argon<float> step1 = neon::reciprocal_sqrt_step(u1, u1);
		const Argon<float> step2 = neon::reciprocal_sqrt_step(u2, u2);
		const Argon<float> step3 = neon::reciprocal_sqrt_step(u3, u3);
		const Argon<float> step4 = neon::reciprocal_sqrt_step(u4, u4);
		const Argon<float> out1 = scaled1 * step1;
		const Argon<float> out2 = scaled2 * step2;
		const Argon<float> out3 = scaled3 * step3;
		const Argon<float> out4 = scaled4 * step4;
		out1.StoreTo(out);
		out2.StoreTo(out + 4);
		out3.StoreTo(out + 8);
		out4.StoreTo(out + 12);
	}
	for (; left > 0; left -= 4, out += 4) {
		const Argon<float> u = to_float(held(Argon<float>::Load(out)));
		((u * top) * neon::reciprocal_sqrt_step(u, u)).StoreTo(out);
	}
}

/// Render @p n samples of the exciter into @p out (which must have room for that rounded up to 8), at @p gain, and if
/// @p kMakeUp soft-clip a strike or a pluck to its ceiling. Returns false, writing nothing, if there's nothing: a
/// strike or pluck that's over.
///
/// A sustained exciter isn't clipped. Its level leaves its peaks well under the ceiling, where the clip would change
/// it by a small fraction of a dB and dull clicks.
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
		// 16·(u(1 − u))², u = position / length: one smooth hump, 0 once u reaches 1. As far as it goes, in whole
		// eights, and silence after it
		const auto left = static_cast<int32_t>(std::min(static_cast<uint32_t>(n), coeffs.length - state.position));
		const int32_t whole_eights = (left + 7) & ~7;
		Argon<float> u = (Argon<float>{0.f, 1.f, 2.f, 3.f} + static_cast<float>(state.position)) * coeffs.step;
		const Argon<float> u_step{4.f * coeffs.step}; // (a vector: as a scalar it's loaded and duplicated every loop)
		const Argon<float> one{1.f};
		// Soft-clipped, it's c·w·(3 − w²)/2 with w the hump over 1.5c (SoftClip), which is never below 0
		const SoftClip clip{ceiling};
		const Argon<float> scale{16.f * gain * (kMakeUp ? clip.over : 1.f)};
		const auto hump = [&](Argon<float> at) __attribute__((always_inline)) {
			const Argon<float> clamped = at.Min(one);
			const Argon<float> root = clamped * (one - clamped);
			const Argon<float> w = (root * root) * scale;
			if constexpr (!kMakeUp) {
				return w;
			}
			const Argon<float> held = w.Min(one);
			return (held * clip.out) * neon::reciprocal_sqrt_step(held, held);
		};
		for (int32_t i = 0; i < whole_eights; i += 8) {
			const Argon<float> next = u + u_step;
			const Argon<float> first = hump(u);
			const Argon<float> second = hump(next);
			u = next + u_step;
			first.StoreTo(out + i);
			second.StoreTo(out + i + 4);
		}
		const Argon<float> silence{0.f};
		for (int32_t i = whole_eights; i < n; i += 8) {
			silence.StoreTo(out + i);
			silence.StoreTo(out + i + 4);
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
			if (coeffs.hold == 0 && !coeffs.bursts) {
				plain_noise(n, state, out, coeffs.threshold);
			}
			else {
				held_noise(n, state, out, coeffs.threshold, coeffs.hold, coeffs.hold_jitter, coeffs.bursts);
			}
		}
		if (kMakeUp && coeffs.type == Exciter::PLUCK) {
			// The clip's scale goes in with the lowpass's gain, and comes off what the lowpass keeps
			const float over = SoftClip{ceiling}.over;
			state.lowpass *= over;
			lowpass_in_place(n, coeffs.pole, gain * over, state, out);
			state.lowpass *= 1.5f * ceiling;
			saturate(out, n, ceiling);
		}
		else {
			lowpass_in_place(n, coeffs.pole, gain, state, out);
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
