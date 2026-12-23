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
	/// A periodic exciter: its make-up for its own resonator (part.cpp's sustain_makeup())
	float sustain = 1.f;
	/// What it's scaled by once it's been soft-clipped: its sustain make-up, and a pulse train's level for its rate
	float after = 1.f;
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
	const Argon<float> zero{0.f};
	const Argon<float> p{pole};
	const ArgonHalf<float> squared = (p * p).GetLow();
	const Argon<float> from_zeroth = Argon<float>{1.f, 0.f, 1.f, 0.f} + (p * Argon<float>{0.f, 1.f, 0.f, 1.f});
	const Argon<float> powers = from_zeroth * Argon<float>{ArgonHalf<float>{1.f}, squared}; // pole^0 .. pole^3
	Argon<float> decay = powers * p;
	const Argon<float> first = powers * ((Argon<float>{1.f} - p) * gain);
	return {
	    .decay = decay,
	    .decay_far = decay.Multiply(decay.GetLane<3>()),
	    .column = {first, zero.Extract<3>(first), zero.Extract<2>(first), zero.Extract<1>(first)},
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

/// Eight samples of the lowpass, and the eighth in every lane: the next eight's last output
struct Settled {
	Argon<float> first;
	Argon<float> second;
	Argon<float> y;
};

/// Eight samples of the lowpass, from their two fed sums (feed()) and the last output before them, @p y. Each vector
/// takes y in one multiply-accumulate, the second through pole^5..8 (its own fed sum having the first's lane 3 added
/// through pole^1..4)
[[gnu::always_inline]] inline Settled settle(const Lowpass& l, Argon<float> first, Argon<float> second,
                                             Argon<float> y) {
	second = second.MultiplyAdd(l.decay, first.GetLane<3>());
	Argon<float> last = second.MultiplyAdd(l.decay_far, y);
	return {.first = first.MultiplyAdd(l.decay, y), .second = last, .y = Argon<float>{last.GetLane<3>()}};
}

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
/// yet: that's a loop of its own (lowpass_in_place()), so neither runs out of registers.
///
/// Every kind of noise goes through the one loop, so it costs the same however it's set:
/// - It's held: a clock steps on by @p hold a sample, and a sample takes its own random number only when the clock
///   wraps, keeping the last one taken until then. Within four samples the last one taken is carried along in two
///   lane shifts. A hold of 0 passes every sample.
/// - Its holds vary in length: each hold's clock steps by @p hold +- up to @p jitter by the lower bits of
///   the hold's random number. The step changes from the next four samples.
/// - @p threshold thins it. A hold is let through only if its random number's size, Q31, is that or more. (The
///   generator's top bits, which this reads, are its best.) 0 lets all through.
/// - A hold that's let through is its random number as a float, −1 to 1. In @p bursts each of its samples is its own
///   random number's sign instead, ±1: a burst of noise for as long as the hold.
///
/// The loop runs whole eights, on past the block's end, and each stream moves on four numbers a loop. So what's
/// worked out past a block's end is dropped: a block that isn't whole eights leaves the next with different noise
/// than it would have had. It's noise either way. The hold clock and the held number do carry on from the block's own
/// last sample, so a hold is as long however the blocks fall.
///
/// It's kept out of line. Inlined into render_exciter(), the compiler shares a register between two of the loop's
/// values, the step's slow multiplies can't overlap the rest, and the loop takes about a sixth longer (llvm-mca's
/// Cortex-A9).
[[gnu::noinline]] inline void held_noise(int32_t n, ExciterState& state, float* out, uint32_t threshold, uint32_t hold,
                                         uint32_t jitter, bool bursts) {
	if (n <= 0) {
		return;
	}
	Argon<uint32_t> first_stream = Argon<uint32_t>::Load(&state.noise[0]);
	Argon<uint32_t> second_stream = Argon<uint32_t>::Load(&state.noise[4]);
	const Argon<int32_t> gate{static_cast<int32_t>(threshold)};
	// The hold clock. A hold of 0 is run as the longest step, 2^32 − 1, from the middle of the clock, which wraps at
	// every sample of a block: it needs no case of its own. The phase kept between blocks is left alone then
	const bool holds = hold != 0;
	const Argon<uint32_t> even_step{holds ? hold : 0xFFFFFFFFu};
	const Argon<int32_t> most_jitter{static_cast<int32_t>(jitter)};
	const Argon<uint32_t> steps_on{1u, 2u, 3u, 4u};
	Argon<uint32_t> clock{holds ? state.hold_phase : 0x80000000u};
	Argon<int32_t> held{state.held};
	// A hold's step: the even one, moved by a share of the jitter. The share is the low 24 bits of the hold's number,
	// as Q31. The sample's size is in its top bits, so a hold's length doesn't follow its value
	const auto step_of = [&](Argon<int32_t> number) __attribute__((always_inline)) {
		return even_step + number.ShiftLeft(8).MultiplyFixedQMax(most_jitter).As<uint32_t>();
	};
	Argon<uint32_t> clock_step = step_of(held);
	// In bursts a sample is its own random number, shifted up until it saturates: ±1 by its sign. Otherwise it's the
	// held number, shifted by 0
	const Argon<uint32_t> bursting{bursts ? 0xFFFFFFFFu : 0u};
	const Argon<int32_t> to_full{bursts ? 31 : 0};
	// Four samples' clock phases, after each has stepped on
	const auto step_on = [&]() __attribute__((always_inline)) {
		Argon<uint32_t> phases =
		    clock + (clock_step * steps_on); // (not const: Argon's const GetLane() doesn't compile)
		clock = Argon<uint32_t>{phases.GetLane<3>()};
		return phases;
	};
	// The number each of four samples holds, from their own random numbers and clock phases
	const auto hold_four = [&](Argon<int32_t> random, Argon<uint32_t> phases) __attribute__((always_inline)) {
		// A lane whose clock didn't wrap keeps the number held before these four, unless a lane before it wrapped: then
		// it takes that one's, reaching back one lane, then two, to the last that did
		Argon<uint32_t> taken{(phases < clock_step).native()};
		Argon<int32_t> number = taken.BitwiseSelect(random, held);
		number = taken.BitwiseSelect(number, held.Extract<3>(number));
		// (Lane 0 is marked by lane 3's wrap here. It makes no difference: unwrapped, it already has the held number,
		// which is all it would be given)
		taken = taken | taken.Extract<3>(taken);
		number = taken.BitwiseSelect(number, held.Extract<2>(number));
		held = Argon<int32_t>{number.GetLane<3>()};
		clock_step = step_of(held);
		return number;
	};
	// Four samples, from the numbers they hold and their own random numbers
	const auto samples = [&](Argon<int32_t> number, Argon<int32_t> random) __attribute__((always_inline)) {
		// (A number is never −2^31, whose size wouldn't fit: a generator's are odd)
		const Argon<uint32_t> through{(number.Absolute() >= gate).native()};
		const Argon<int32_t> source = bursting.BitwiseSelect(random, number).ShiftLeftSaturate(to_full);
		return (source.ConvertTo<float, 31>().As<uint32_t>() & through).As<float>();
	};
	// Eight samples into @p at. Their clock phases and held numbers go to @p phases_out and @p held_out, if given
	const auto eight = [&](float* at, uint32_t* phases_out, int32_t* held_out) __attribute__((always_inline)) {
		const Argon<int32_t> first_random = next(first_stream).As<int32_t>();
		const Argon<int32_t> second_random = next(second_stream).As<int32_t>();
		const Argon<uint32_t> first_phases = step_on();
		const Argon<int32_t> first_held = hold_four(first_random, first_phases);
		const Argon<uint32_t> second_phases = step_on();
		const Argon<int32_t> second_held = hold_four(second_random, second_phases);
		samples(first_held, first_random).StoreTo(at);
		samples(second_held, second_random).StoreTo(at + 4);
		if (phases_out != nullptr) {
			first_phases.StoreTo(phases_out);
			second_phases.StoreTo(phases_out + 4);
			first_held.StoreTo(held_out);
			second_held.StoreTo(held_out + 4);
		}
	};
	// The loop keeps nothing for the block's end. The last eight are done by a copy of it that stores their clock
	// phases and held numbers: the block's last sample is among them
	alignas(16) std::array<uint32_t, 8> phases;
	alignas(16) std::array<int32_t, 8> numbers;
	int32_t i = 0;
	for (; i + 8 < n; i += 8) {
		eight(out + i, nullptr, nullptr);
	}
	eight(out + i, phases.data(), numbers.data());
	first_stream.StoreTo(&state.noise[0]);
	second_stream.StoreTo(&state.noise[4]);
	const uint32_t last = static_cast<uint32_t>(n - 1) % 8u;
	state.held = numbers[last];
	state.hold_phase = holds ? phases[last] : state.hold_phase;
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
/// and gets brighter instead. What comes out is then scaled by @p after, in the same multiplies
///
/// That's c·u·(3 − u²)/2, and (3 − a·b)/2 is a single NEON instruction, there for square roots (VRSQRTS)
struct SoftClip {
	float scale;      ///< 1.5c
	float over;       ///< What turns x into u: 1 / 1.5c
	Argon<float> out; ///< c·after

	[[gnu::always_inline]] SoftClip(float ceiling, float after)
	    : scale{1.5f * ceiling}, over{reciprocal_lane(scale)}, out{ceiling * after} {}
	/// Four samples of u to four of y
	[[gnu::always_inline]] Argon<float> operator()(Argon<float> u) const {
		// (Held to ±1 by going to Q31 and back, which saturates and needs no register for either)
		const Argon<float> held = u.ConvertTo<int32_t, 31>().ConvertTo<float, 31>();
		return (held * out) * neon::reciprocal_sqrt_step(held, held);
	}
};

/// The colour lowpass: @p out through it in place, at @p gain, then soft-clipped by @p clip if @p kClip, eight samples
/// a loop, for @p n samples rounded up to 8. It carries on from the block's own last sample. Everything of both
/// vectors' lowpass that doesn't wait on its last output comes first. Then the last output comes in (settle())
///
/// To clip it runs at the clip's own scale, its output u, so there's nothing to multiply by between the two. What it
/// carries between blocks isn't at that scale, which moves with the gain.
///
/// Each pass clips and stores the eight before while it filters the next: a vector's own steps each wait on the last,
/// so on its own it would leave the A9 idle
template <bool kClip>
[[gnu::always_inline]] inline void lowpass_in_place(int32_t n, float pole, float gain, const SoftClip& clip,
                                                    ExciterState& state, float* out) {
	if (n <= 0) {
		return;
	}
	const Lowpass colour = lowpass(pole, kClip ? gain * clip.over : gain);
	const auto filter = [&](const float* from, Argon<float> y) __attribute__((always_inline)) {
		return settle(colour, feed(colour, Argon<float>::Load(from)), feed(colour, Argon<float>::Load(from + 4)), y);
	};
	const auto store = [&](const Settled& eight, float* to) __attribute__((always_inline)) {
		(kClip ? clip(eight.first) : eight.first).StoreTo(to);
		(kClip ? clip(eight.second) : eight.second).StoreTo(to + 4);
	};
	Settled eight = filter(out, Argon<float>{kClip ? state.lowpass * clip.over : state.lowpass});
	for (int32_t left = n - 8; left > 0; left -= 8) {
		const Settled next = filter(out + 8, eight.y);
		store(eight, out);
		eight = next;
		out += 8;
	}
	store(eight, out);
	alignas(16) std::array<float, 8> last;
	eight.first.StoreTo(last.data());
	eight.second.StoreTo(last.data() + 4);
	const float carried = last[static_cast<uint32_t>(n - 1) % 8u];
	state.lowpass = kClip ? carried * clip.scale : carried;
}

} // namespace exciter_internal

/// Whether an exciter's output is soft-clipped (SoftClip) before its resonator takes it in
inline constexpr bool kSaturateExciters = true;
/// The most an exciter's output may reach, as a multiple of its gain: a hard strike's pulse is twice it, a held
/// waveform at that gain peaks at it
inline constexpr float kExciterCeiling = 1.f;

/// Soft-clip @p n samples of @p out (rounded up to 8, which it must have room for) in place, to @p ceiling and scaled
/// by @p after (SoftClip)
[[gnu::always_inline]] inline void saturate(float* out, int32_t n, float ceiling, float after = 1.f) {
	const exciter_internal::SoftClip clip{ceiling, after};
	const Argon<float> over{clip.over};
	for (int32_t i = 0; i < n; i += 8) {
		const Argon<float> first = clip(Argon<float>::Load(out + i) * over);
		const Argon<float> second = clip(Argon<float>::Load(out + i + 4) * over);
		first.StoreTo(out + i);
		second.StoreTo(out + i + 4);
	}
}

/// Render @p n samples of the exciter into @p out (which must have room for that rounded up to 8), at @p gain, and if
/// @p kClip soft-clip it to its ceiling and scale it by its make-up (ExciterCoeffs::after). Returns false, writing
/// nothing, if there's nothing: a strike or pluck that's over.
///
/// The gain is the block's, not ramped across it: an exciter is sustained (sustained()) or over in milliseconds, where
/// a step a block can't be heard
template <bool kClip = kSaturateExciters>
[[gnu::always_inline]] inline bool render_exciter(const ExciterCoeffs& coeffs, float gain, int32_t n,
                                                  ExciterState& state, float* out) {
	using namespace exciter_internal;
	const float ceiling = kExciterCeiling * coeffs.ceiling * gain;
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
		if constexpr (kClip) {
			saturate(out, n, ceiling, coeffs.after);
		}
	}
	else {
		// The rest are made without the gain, then go through the colour lowpass, which has it, and the soft clip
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
		lowpass_in_place<kClip>(n, coeffs.pole, gain, SoftClip{ceiling, coeffs.after}, state, out);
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
