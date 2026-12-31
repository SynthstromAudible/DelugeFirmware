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

#include "dsp/core/neon_estimates.h"
#include "dsp/fixed/osc/physical/common.h"
#include "dsp/fixed/osc/physical/state.h"
#include <algorithm>
#include <argon.hpp>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>

/// @file
/// @brief The string: a delay-line loop (a comb filter, Karplus-Strong style), in floats, four or eight samples at a
/// time. From here on, "comb" means the strike-position comb (comb_excitation()).
///
/// A sample is the input plus the samples a period back through a four tap FIR, which is both the loop's fractional
/// delay (a cubic Lagrange interpolation: a linear one loses a few percent of a high note every period, which a note
/// thousands of periods a second can't afford) and its loss (the tone: a dip of c·ω² at low ω, darkening as
/// [c, 1 − 2c, c] would, without moving the delay), with the loop gain folded in. The four taps' moments say it:
/// their sum is 1, their delay the period, their second moment 2c and their third 0. Their gain is never above 1 at
/// any frequency (checked across fraction and tone), so the loop's stable. The nearest tap is period − 1 back, at least
/// 4, so even the last of four samples worked out at once reads only samples written before the four began: no
/// recursion inside a vector, and the loop is a few loads and multiply-accumulates per four samples.
///
/// The line is a ring with copies of its ends past them (state.h), so the taps' reads are contiguous wherever they
/// fall. Floats, not 16 bits: rounded to 16 bits, a sample g times one a period back rounds back to it once g·y is
/// within half an LSB of y, so near a gain of 1 (a long decay) a quiet tail, or a DC, stops dying away; rounded
/// toward 0 instead, every trip round takes half an LSB off and high notes die early.
///
/// A real string has no DC, but the loop does: a mode at 0 Hz, which a strike's push sets going, and which the gain
/// that makes up a high note's loss keeps going. So what an exciter puts in goes through a high pass first: its
/// running average over about a period is taken off it (StringState::average). That takes out all of the DC and hardly
/// touches the fundamental, a tenth of a dB. Nothing's measured and fed back, so there's nothing to go unstable.
///
/// A stiff string's overtones run sharp of the harmonics, more the higher they go. An allpass in the loop
/// (stiff_loop()) does that: its delay's longest at 0 Hz and falls as the frequency rises, so the higher a partial, the
/// shorter its trip round and the sharper it is. The line's taps are moved in by the allpass's delay at the
/// fundamental, so that stays in tune. It feeds back from four samples ago to run efficiently.
namespace deluge::dsp::fixed::physical {

/// How far sharp a string plucked or struck at kStringStretchLevel starts: a harder one pulls it tighter, so higher,
/// and it settles back as it rings out (part.cpp's string_stretch()). Never past twice this. A sustained exciter
/// that goes on evenly soon leaves it at pitch (state.h's InputTrack::fresh). To be tuned by ear
inline constexpr float kStringPitchDrop = 0.005f;
/// The level (the RMS of the energy its loop holds, full scale 1) at which a string's stretched kStringPitchDrop. A
/// pluck at the default osc volume's gain (2^26 in Q31) is a little louder, about 0.008, and starts about 11 cents
/// sharp; a strike about 6
inline constexpr float kStringStretchLevel = 0.006f;

/// Clamp @p period, in samples, to the loops a string can play: kMinStringPeriod to kMaxStringPeriod.
[[gnu::always_inline]] inline float legal_string_period(float period) {
	return clamp_lane(period, static_cast<float>(kMinStringPeriod), static_cast<float>(kMaxStringPeriod));
}

/// Store four samples @p y into a string's ring at @p at, and into the guard copies past the ring's ends.
///
/// The guard copies (state.h) make any four-sample read one contiguous load, even across an end of the ring. A read
/// runs at most 7 samples past the ring's end, or starts at most 3 before its start.
/// - Four starting below 8 are copied past the ring's end. That covers every store that writes the ring's first 7.
/// - Four starting in the ring's last 7 are copied before its start. That covers every store that writes its last 3.
///
/// @param at Where the four start, below kStringLength. Four starting within 3 of the end run on past it. Their copy
///        before the start puts the samples past the end at the ring's start, where they belong.
[[gnu::always_inline]] inline void store_ring(float* line, Argon<float> y, uint32_t at) {
	y.StoreTo(line + at);
	if (at < 8) [[unlikely]] {
		y.StoreTo(line + at + kStringLength);
	}
	if (at > kStringLength - 8) [[unlikely]] {
		y.StoreTo(line + at - kStringLength);
	}
}

/// Zero @p count samples of a string's ring from ring index @p first, then refresh the guard copies past its ends.
///
/// @param first Where the stretch starts, below kStringLength.
/// @param count At most kStringLength. The stretch can run past the ring's end. The rest of it is cleared from the
///        ring's start.
///
/// The taps read the guard copies as copies of the ring's ends (store_ring()), so the copies are taken again from the
/// ring as it is now. The ones the taps read already matched the ring, so only the samples just zeroed change.
inline void zero_ring(float* line, uint32_t first, uint32_t count) {
	const uint32_t to_end = static_cast<uint32_t>(kStringLength) - first;
	std::fill_n(line + first, std::min(count, to_end), 0.f);
	if (count > to_end) { // past the ring's end: the rest from its start
		std::fill_n(line, count - to_end, 0.f);
	}
	std::copy_n(line + kStringLength - kStringFront, kStringFront, line - kStringFront);
	std::copy_n(line, kStringBack, line + kStringLength);
}

/// Copy @p count samples of a string's ring from ring index @p first, times @p scale, to @p to.
///
/// @param first Where the stretch starts, below kStringLength.
/// @param count At most kStringLength. The stretch can run past the ring's end. The rest of it comes from the ring's
///        start.
inline void copy_from_ring(const float* line, uint32_t first, uint32_t count, float scale, float* to) {
	const Argon<float> scale_vector{scale};
	while (count > 0) {
		const uint32_t run = std::min(count, static_cast<uint32_t>(kStringLength) - first);
		uint32_t i = 0;
		for (; i + 4 <= run; i += 4) {
			(Argon<float>::Load(line + first + i) * scale_vector).StoreTo(to + i);
		}
		for (; i < run; i++) {
			to[i] = (Argon<float>{line[first + i]} * scale_vector).GetLane<0>();
		}
		to += run;
		count -= run;
		first = 0;
	}
}

/// Zero the part of a reused line that this block's taps could read but the string hasn't written.
///
/// A line can be handed on from an old note without being cleared, so its ring may hold that note's samples.
/// StringState::clean says how far back from the write position the ring is known clean. This clears from there out
/// to @p reach with zero_ring(), and sets clean to @p reach. Each sample is cleared at most once: on a new line that is
/// as far as the taps reach, and after that only as far as the period has grown.
///
/// @param reach One past the farthest tap: the block's whole period + 3. With a glide, the largest whole period of its
///        runs + 3. The taps sit on a run's whole period whatever its fraction (string_coeffs_on()).
///
/// Why period + 3 is enough: lane 0 of the block's first vector reads from period − 1 to period + 2 back. Every later
/// lane and vector reads nearer samples, or samples this block has written.
///
/// Why it can't reach live samples: reach is at most kMaxStringPeriod + 3, short of the ring. While a comb runs, the
/// whole period is at most kCombMaxPeriod, or kCombMaxPeriod + kMaxGlideWholes on a glide's runs (part.cpp). So reach
/// is at most 1247, and the clear starts 2016 − 1247 = 769 ahead of write. The comb's history reaches at most
/// kCombOffset + kMaxBlock − 1 = 767 ahead. That leaves one sample between them. part.cpp asserts that margin beside
/// kMaxGlideWholes, from the constants themselves. state.h's assert on kCombMaxPeriod is the same sum, with
/// kMaxGlideWholes and kMaxBlock written in as numbers.
inline void clear_unwritten(float* line, StringState& state, uint32_t reach) {
	static_assert(kMaxStringPeriod + 3 < kStringLength);
	if (reach <= state.clean) [[likely]] {
		return;
	}
	const uint32_t first = ring_back(state.write, reach); // the farthest back, then on round the ring
	const uint32_t count = reach - state.clean;
	state.clean = reach;
	zero_ring(line, first, count);
}

/// sin(π · @p over_loop), 1 / a legal loop, by its Taylor series to x^7. π / loop is at most π/5, so the series' error
/// is under a float's last bit
[[gnu::always_inline]] inline float sin_pi_times(float over_loop) {
	const float x = over_loop * 3.14159265f;
	const float x2 = x * x;
	return x * (1.f - ((x2 * (1.f / 6.f)) * (1.f - ((x2 * 0.05f) * (1.f - (x2 * (1.f / 42.f)))))));
}

/// A string's coefficients: its loop @p period in samples (fractional, legal), its @p damping (0 to 1) and @p tone (0
/// dark to 1 bright), with its taps on @p whole: at delays whole − 1 .. whole + 2, so the period must be from whole to
/// whole + 1, both ends included. At a whole period either whole either side of it gives the same filter, a tap along
/// (Lagrange's taps and the dip's moments hold for any delay, not just 1 to 2): so a glide can pass through one from
/// one whole to the next (part.cpp's plan_glide())
///
/// The taps take something from the fundamental every time round: the tone's loss, and a little of the
/// interpolation's. A high note goes round thousands of times a second, so it loses a lot. The loop gain makes up that
/// loss. It's worked out from the taps' own response at the fundamental, so, within the limit below, the fundamental
/// dies away in the T60 asked. But the gain is never above the longest T60's gain (kLongestDecayRate, 8 s), which is
/// under 1. So the make-up only works while the decay asked is faster than the longest T60's by at least the loss.
/// The tone eases off for high notes, so the loss is at most 3 nepers a second (a T60 of 2.3 s). An undamped high
/// note gets both losses, so it rings for about 1.8 s.
///
/// @p loop is the whole loop's period at the fundamental, the taps and the allpass (stiff_loop()): that's what the
/// fundamental's response, the tone's limit and the T60 go by. @p over_loop is 1 / that, and @p s sin(π / loop). The
/// allpass passes everything at a gain of 1
[[gnu::always_inline]] inline StringCoeffs string_coeffs_on(float period, uint32_t whole, float damping, float tone,
                                                            float loop, float over_loop, float s, float allpass) {
	const float f = period - static_cast<float>(whole);
	// c·ω0² a period, (fs / period) periods a second, at most 3 a second: c at most 3·period³ / ((2π)²·fs)
	const float c = Argon<float>{0.25f * (1.f - clamp_lane(tone, 0.f, 1.f))}
	                    .Min(Argon<float>{1.7232e-6f * loop * loop * loop})
	                    .GetLane<0>();

	// Lagrange's taps for a delay of d = 1 + f past the first, plus 2c of those whose moments are (0, 0, 1, 0) about it
	const float d = 1.f + f;
	const Argon<float> lagrange =
	    Argon<float>{(d - 1.f) * (d - 2.f) * (d - 3.f) * (-1.f / 6.f), d * (d - 2.f) * (d - 3.f) * 0.5f,
	                 d * (d - 1.f) * (d - 3.f) * -0.5f, d * (d - 1.f) * (d - 2.f) * (1.f / 6.f)};
	const Argon<float> dip{1.f - (0.5f * d), ((3.f * d) - 5.f) * 0.5f, (4.f - (3.f * d)) * 0.5f, (d - 1.f) * 0.5f};
	const Argon<float> shape = lagrange.MultiplyAdd(dip, 2.f * c);

	// The taps' response at the fundamental, ω = 2π / loop: |Σ shape_k·e^(−jkω)|. cos ω and sin ω come from
	// sin(ω/2) = sin(π / loop), then the angle's doubled and tripled
	const float cos1 = 1.f - (2.f * s * s);
	// 2s·√(1 − s²), the root by its series to s⁴
	const float sin1 = 2.f * s * (1.f - (0.5f * s * s) - (0.125f * s * s * s * s));
	const float cos2 = (2.f * cos1 * cos1) - 1.f;
	const float sin2 = 2.f * sin1 * cos1;
	const Argon<float> real = shape * Argon<float>{1.f, cos1, cos2, (cos1 * cos2) - (sin1 * sin2)};
	const Argon<float> imaginary = shape * Argon<float>{0.f, sin1, sin2, (sin1 * cos2) + (cos1 * sin2)};
	ArgonHalf<float> sums =
	    real.GetLow().PairwiseAdd(imaginary.GetLow()) + real.GetHigh().PairwiseAdd(imaginary.GetHigh());
	const float re = sums.GetLane<0>();
	const float im = sums.GetLane<1>();
	// The gain per trip round the loop for the T60, made up for the response (1 / √(re² + im²)), but no more than the
	// longest T60's
	const Argon<float> wanted = fast_exp2(Argon<float>{-decay_rate(damping) * loop});
	const Argon<float> most = fast_exp2(Argon<float>{-kLongestDecayRate * loop});
	const Argon<float> gain = (wanted * neon::reciprocal_sqrt<2>(Argon<float>{(re * re) + (im * im)})).Min(most);
	// (Set one at a time: GCC clears a braced StringCoeffs by calling memset(), saving all of these around it)
	StringCoeffs coeffs;
	coeffs.period = whole;
	coeffs.period_samples = period;
	coeffs.loop_samples = loop;
	coeffs.over_loop = over_loop;
	coeffs.allpass = allpass;
	(shape * gain).StoreTo(coeffs.taps.data());
	return coeffs;
}

/// atan(@p t), to about 1e-5
[[gnu::always_inline]] inline float string_atan(float t) {
	const bool big = std::abs(t) > 1.f;
	const float x = big ? reciprocal_lane(t) : t;
	const float x2 = x * x;
	const float x4 = x2 * x2;
	// A minimax polynomial in x², times x. In pairs, which don't wait on each other as Horner's rule would
	const Argon<float> pairs = Argon<float>{0.99997726f, 0.19354346f, 0.05265332f, 0.f}.MultiplyAdd(
	    Argon<float>{-0.33262347f, -0.11643287f, -0.0117212f, 0.f}, x2);
	ArgonHalf<float> low = pairs.GetLow();
	ArgonHalf<float> high = pairs.GetHigh();
	const float near = x * (low.GetLane<0>() + (x4 * (low.GetLane<1>() + (x4 * high.GetLane<0>()))));
	if (!big) {
		return near;
	}
	return (t > 0.f ? 1.57079633f : -1.57079633f) - near;
}

/// How stiff a string is with its shape at 0 (stiff_loop()): how far sharp its overtones run, more the higher they are.
/// At 0.1 the 2nd, 3rd, 4th and 8th harmonics are about 0.6, 1.5, 3 and 9 cents sharp, up to 440 Hz or so. On higher
/// notes the upper ones go less far. At 0 they're harmonic, as a bow leaves them (part.cpp's fresh_stiffness())
inline constexpr float kLoosestString = 0.1f;
/// And with its shape at 1: about 25, 52, 75 and 133 cents
inline constexpr float kStiffestString = 0.4f;

/// The most a string's stiffness moves in a sample: all the way in 150 ms. Its taps' period moves as it does, on the
/// lowest notes by nearly 4 samples a block of kMaxBlock. Any faster and it could jump, not glide (part.cpp's
/// kMaxGlideWholes)
inline constexpr float kStiffnessStep = (kStiffestString - kLoosestString) / (0.15f * 44100.f);

/// The stiffness a string's resonator's @p shape, 0 to 1 and held to it, asks for: in a straight line from
/// kLoosestString to kStiffestString
[[gnu::always_inline]] inline float string_stiffness(float shape) {
	return kLoosestString + ((kStiffestString - kLoosestString) * clamp_lane(shape, 0.f, 1.f));
}

/// The shortest loop with an allpass in it: its taps' period, the loop less the allpass's delay, 4 samples and a
/// little, has to be at least kMinStringPeriod
inline constexpr float kMinStiffLoop = static_cast<float>(kMinStringPeriod) + 4.25f;

/// An undamped string's tone (string_coeffs(): 1 the brightest, its overtones ringing as long as its fundamental; 0
/// the darkest). It darkens from there to 0 in a straight line across the damping's menu (part.cpp), so even the
/// longest-ringing string mellows as it goes
inline constexpr float kUndampedStringTone = 0.8f;

/// A loop of @p loop samples (legal), made stiff: its taps' period, and its allpass's coefficient, 1 for none
struct StiffLoop {
	float period;
	float allpass;
};

/// Work out the allpass that makes a loop sound stiff, and the taps' period that keeps its fundamental in tune.
///
/// The allpass is y = a·u + u₋₄ − a·y₋₄: a first order one on every fourth sample. Reaching back 4, a vector of four
/// waits on nothing in itself, so it costs about a third of what a plain first order one (reaching back 1) does.
///
/// Let K = (1 − a) / (1 + a). It delays a frequency ω by 2·atan(K·tan(2ω)) / ω samples. That's 4K at 0 Hz, and with K
/// over 1 it falls toward 4 as the frequency rises, so overtones go round faster than the fundamental. It wavers on the
/// way, by less the higher, every 11 kHz.
///
/// A plain one needs K' = @p stiffness / tan(π / loop) to make the overtones the same number of cents sharp at every
/// pitch. K = √(1 + (K' / 4)²) bends the lower harmonics about as far as that does, up to 440 Hz or so. On higher notes
/// it runs out of samples to take off, and K falls to 1, a delay of 4 and no more. @p sin1 is sin(π / loop).
///
/// Loops under kMinStiffLoop samples, notes above 4.8 kHz, have no room for it: their coefficient's 1, which
/// render_string_narrow() takes as none.
[[gnu::always_inline]] inline StiffLoop stiff_loop(float loop, float sin1, float stiffness) {
	if (is_negative_bits(loop - kMinStiffLoop)) {
		return {.period = loop, .allpass = 1.f};
	}
	// The cosine of x = π / loop, √(1 − sin²) by its series to sin⁶, then the sine and cosine of 2x and 4x
	const float square1 = sin1 * sin1;
	const float cos1 = 1.f - (square1 * (0.5f + (square1 * (0.125f + (square1 * 0.0625f)))));
	const float sin2 = 2.f * sin1 * cos1;
	const float cos2 = 1.f - (2.f * sin1 * sin1);
	const float sin4 = 2.f * sin2 * cos2;
	const float cos4 = 1.f - (2.f * sin2 * sin2);
	const float quarter = 0.25f * stiffness * cos1 * reciprocal_lane(sin1);
	const float square = 1.f + (quarter * quarter);
	const float k = square * neon::reciprocal_sqrt<2>(Argon<float>{square}).GetLane<0>();
	// Its delay at the fundamental, atan(K·tan(4x)) / x: 4, and what K over 1 adds
	const float over = (k - 1.f) * sin4 * cos4 * reciprocal_lane((cos4 * cos4) + (k * sin4 * sin4));
	const float delay = 4.f + (string_atan(over) * loop * 0.31830989f);
	return {.period = loop - delay, .allpass = (1.f - k) * reciprocal_lane(1.f + k)};
}

/// A string's coefficients (string_coeffs_on()), its taps on their own period's whole, @p stiffness stiff
/// (string_stiffness())
[[gnu::always_inline]] inline StringCoeffs string_coeffs(float period, float damping, float tone,
                                                         float stiffness = kLoosestString) {
	const float loop = legal_string_period(period);
	const float over_loop = reciprocal_lane(loop);
	const float s = sin_pi_times(over_loop);
	const StiffLoop stiff = stiff_loop(loop, s, stiffness);
	return string_coeffs_on(stiff.period, static_cast<uint32_t>(stiff.period), damping, tone, loop, over_loop, s,
	                        stiff.allpass);
}

/// The comb's delay for a string struck or plucked @p position (0 to 0.5) of the way along it: that much of its period,
/// to the nearest sample, at least 1. 0 (no comb) at position 0, and past kCombMaxPeriod (state.h), where there's no
/// room in the line for its history; held to kCombMaxDelay
[[gnu::always_inline]] inline uint32_t comb_delay(float position, const StringCoeffs& coeffs) {
	if (position <= 0.f || coeffs.period > kCombMaxPeriod) {
		return 0;
	}
	const auto delay = static_cast<uint32_t>((position * coeffs.loop_samples) + 0.5f);
	return std::clamp<uint32_t>(delay, 1, kCombMaxDelay);
}

/// A string struck or plucked along its length: with x each of @p n samples (rounded up to 8) of @p input times
/// @p gain, @p to is x − x @p delay samples before. @p to may be @p input. Striking at p of the way
/// along takes out the harmonics with a node there, every 1/p-th. The gain has the make-up that keeps it about as loud
/// (part.cpp's comb_makeup()): on the way in, so what's kept comes back out at the gain it went in at.
///
/// The samples it needs from earlier blocks are kept in @p line, kCombOffset ahead of where the string writes
/// (state.h). An unprimed comb first clears the kCombMaxDelay samples just before where its history goes. The line can
/// hold an old note's samples there. The comb runs while an excitation comes in, and for its delay after that
/// (part.cpp's string_input()). A string left ringing on its own costs nothing more
[[gnu::noinline]] inline void comb_excitation(const float* input, float gain, float* to, int32_t n, uint32_t delay,
                                              float* line, StringState& state) {
	// Sample i of the block's kept at history + i, wrapped: below kStringLength + kCombOffset + kMaxBlock, so under
	// 2·kStringLength, as ring_wrap() needs
	const uint32_t history = state.write + kCombOffset;
	if (!state.comb.primed) {
		zero_ring(line, ring_wrap(history - kCombMaxDelay), kCombMaxDelay);
		state.comb.primed = true;
	}
	// All of it kept first, so a delay under 8 reads samples just stored, then the difference. Eight at a time
	const Argon<float> gain_vector{gain};
	for (int32_t i = 0; i < n; i += 8) {
		const uint32_t at = history + static_cast<uint32_t>(i);
		const Argon<float> first = Argon<float>::Load(input + i) * gain_vector;
		const Argon<float> second = Argon<float>::Load(input + i + 4) * gain_vector;
		store_ring(line, first, ring_wrap(at));
		store_ring(line, second, ring_wrap(at + 4));
	}
	for (int32_t i = 0; i < n; i += 8) {
		const uint32_t first_at = ring_wrap(history + static_cast<uint32_t>(i));
		const uint32_t second_at = ring_wrap(first_at + 4);
		const Argon<float> first = Argon<float>::Load(line + first_at);
		const Argon<float> second = Argon<float>::Load(line + second_at);
		const Argon<float> first_before = Argon<float>::Load(line + ring_back(first_at, delay));
		const Argon<float> second_before = Argon<float>::Load(line + ring_back(second_at, delay));
		(first - first_before).StoreTo(to + i);
		(second - second_before).StoreTo(to + i + 4);
	}
}

/// How far a string's running average of its input (StringState::average) moves towards each new four samples: its time
/// constant's a trip round the loop. Never over 1, as a loop's at least kMinStringPeriod samples
[[gnu::always_inline]] inline float average_step(const StringCoeffs& coeffs) {
	return 4.f * coeffs.over_loop;
}

/// What a string's taps move by every four samples: from @p from's to @p to's over @p n samples, so the four holding
/// the block's last sample are @p to's own. Exactly 0 when @p from is @p to, for n > 0
[[gnu::always_inline]] inline Argon<float> string_glide(int32_t n, const StringCoeffs& to, const StringCoeffs& from) {
	return (Argon<float>::Load(to.taps.data()) - Argon<float>::Load(from.taps.data())).Multiply(over_fours(n));
}

/// How long after a string's pitch leaps another leap counts in full (string_move()): 50 ms, in samples
inline constexpr int32_t kLeapsApart = 2205;

/// A string's move (state.h's StringMove) over a block of @p n samples in which its taps' period goes @p by samples
/// further, @p last its move over the block before.
///
/// The rate's held to a quarter of a sample a sample, so a leap to a far note, which moves it by far more than that,
/// costs the string little. But leaps to and fro in quick succession at short blocks could pump it up (as
/// string_moving_gain() says), if that were all that counted. So what a leap within kLeapsApart of the last one grows
/// it by past the quarter is owed, and counted over the blocks after. What one shrinks it by past that is let go: that
/// only takes energy out.
[[gnu::always_inline]] inline StringMove string_move(float by, const StringMove& last, int32_t n) {
	const float moved = by + last.owed;
	const float most = 0.25f * static_cast<float>(n);
	const bool leaps = is_positive_bits(std::abs(moved) - most);
	const float past = Argon<float>{moved - most}.Max(Argon<float>{0.f}).GetLane<0>();
	return {.rate = clamp_lane(moved * reciprocal_lane(static_cast<float>(n)), -0.25f, 0.25f),
	        .owed = last.leapt > 0 ? past : 0.f,
	        .leapt = leaps ? kLeapsApart : std::max<int32_t>(last.leapt - n, 0)};
}

/// What a string's taps are scaled by over a block in which their period moves at @p rate (string_move()),
/// having moved at @p last over the block before.
///
/// A line whose delay grows plays some of what it holds twice over, and that's more energy than it held; one that
/// shrinks leaves some out. Without an allpass that does no harm: a sum of taps is never louder than the loudest sample
/// it's from. An allpass can be, though it never adds energy. So the two together could pump an undamped string up
/// until it ran away, its pitch moving fast enough (a semitone either way at 50 Hz).
///
/// √(1 − rate) keeps the line's energy as it was: a string gets a little quieter as it goes flat and louder as it goes
/// sharp, 3 dB an octave, and comes back to where it was. That only holds for a smooth move, so two losses come off
/// too: 2·rate², for a fast one, and three quarters of what the rate's changed by, for one that jerks to and fro. A
/// vibrato hardly has either. What's left is never under a quarter, half the level.
[[gnu::always_inline]] inline float string_moving_gain(float rate, float last) {
	const Argon<float> jerk{rate - last};
	const Argon<float> kept = Argon<float>{1.f - rate - (2.f * rate * rate)} - (jerk.Max(-jerk) * 0.75f);
	return (kept * neon::reciprocal_sqrt<2>(kept)).GetLane<0>();
}

/// Carry the allpass's last four q over from a block at coefficient @p from to one at @p to (stiff_loop()), so they
/// hold the energy they did: q²·(1 − a²) each. As they were, they'd hold more or less of it, and a pitch leaping to and
/// fro could still pump the string up (string_moving_gain()). Nothing to do if either loop has no allpass.
[[gnu::always_inline]] inline void carry_allpass(StringState& state, float from, float to) {
	if (!is_negative_bits(from - 1.f) || !is_negative_bits(to - 1.f)) {
		return;
	}
	// √(b / c) as b / √(b·c)
	const float before = 1.f - (from * from);
	const Argon<float> ratio = neon::reciprocal_sqrt<2>(Argon<float>{before * (1.f - (to * to))}) * before;
	(Argon<float>::Load(state.allpass.data()) * ratio).StoreTo(state.allpass.data());
}

/// The last four of what a string's loop works out sample by sample, as of a block of @p n samples' last. The last four
/// or eight are worked out whole, on past the block's end (the next block writes over them in the line), so those four
/// can start anywhere in what's @p held: the last twelve worked out, or eight for the four-wide loop, the oldest first
template <size_t kHeld>
[[gnu::always_inline]] inline Argon<float> last_four(int32_t n, const std::array<Argon<float>, kHeld>& held) {
	constexpr uint32_t kWidth = 4 * (kHeld - 1);
	alignas(16) std::array<float, 4 * kHeld> lanes;
	for (size_t v = 0; v < kHeld; v++) {
		held[v].StoreTo(&lanes[4 * v]);
	}
	const uint32_t done = (static_cast<uint32_t>(n - 1) % kWidth) + 1; // how many of the last pass are the block's
	return Argon<float>::Load(&lanes[done]);
}

/// Render @p n samples of a string, added into @p out (Q31), eight samples a loop, and return their loudest sample's
/// size, full scale 1.
///
/// That size takes in the whole of any peak in the block. It also takes in the up to 7 samples past @p n that the last
/// loop works out.
///
/// A string plays through this for periods from kMinWideStringPeriod up, and through render_string_narrow() below
/// that. The eight samples are two vectors whose chains of multiply-accumulates interleave. The A9's NEON unit issues
/// in order, so one chain on its own leaves it waiting. Every tap of the second vector must be far enough back not to
/// need the first, and kMinWideStringPeriod is where that starts.
///
/// A string left ringing on its own, its taps still, plays through render_string_ringing() instead. Every other one
/// plays through this, so but for its input's gain it costs the same however it's set. The loop always does all that
/// the fullest string needs:
/// - It adds to @p out. A caller with nothing there yet clears it first.
/// - It adds @p input in, less its running average (StringState::average). With no excitation, the caller passes zeros.
/// - Its taps step from @p from's to @p to's. With no glide they step by exactly 0.
/// - It runs through @p to's allpass.
///
/// @tparam kGain Whether the input's scaled by @p gain. Most needn't be, and skip the multiply.
/// @param level What the output's scaled by (common.h's OutputLevel): a step every four samples, from the first four
///        on. Only the output is: the line, and the loudest sample returned, are the string's own.
/// @param input The excitation: floats, or zeros for none.
/// @param gain What the input's scaled by as it goes in. Not read unless @p kGain.
/// @param to The block's coefficients. Its taps are those for the block's last four samples.
/// @param from The taps as they were just before the block. Pass @p to itself for no glide.
/// @param line The string's delay line, kStringFront floats into its kStringStorage.
///
/// @p out and @p input need room for the block rounded up to 8. @p input's samples past n must be finite, but aren't
/// heard: what comes of them is written over by the next block.
///
/// The allpass (stiff_loop()): the taps' sum u goes through it, and then the input is added. It's q = u − a·q₋₄, then
/// y = a·q + q₋₄. Its last four q are kept in @p state.
///
/// The glide: the taps move in a straight line from @p from's to @p to's, a step every four samples. So a moving period
/// moves smoothly, not a block at a time. Both sets of taps must sit on the same whole period (string_coeffs_on()).
/// Each step's taps are a mix of two filters whose gain is never above 1, so the mix's gain is never above 1 either.
/// When @p from is @p to, the step is exactly 0 and the taps stay as they are.
template <bool kGain>
[[gnu::noinline, PHYSICAL_NO_REORDER]] inline float
render_string_wide(int32_t* out, int32_t n, const OutputLevel& level, const float* input, float gain,
                   const StringCoeffs& to, const StringCoeffs& from, float* line, StringState& state) {
	// (not const: GetLane() needs it so)
	Argon<float> taps = Argon<float>::Load(from.taps.data());
	const Argon<float> glide = string_glide(n, to, from);
	// The output's level for each four of an eight, in a lane each
	ArgonHalf<float> scale = ArgonHalf<float>{level.start} + (ArgonHalf<float>{-1.f, 0.f} * level.step);
	const ArgonHalf<float> scale_step{2.f * level.step};
	// The allpass's coefficient, and less it, for its q
	const ArgonHalf<float> bend{to.allpass, -to.allpass};
	Argon<float> q = Argon<float>::Load(state.allpass.data());
	// The input's average, taken off it
	const float towards = average_step(to);
	// (the input's gain with it, as there's no register to spare)
	const ArgonHalf<float> input_steps = kGain ? ArgonHalf<float>{towards, gain} : ArgonHalf<float>{towards};
	const auto input_at = [&](const float* at) __attribute__((always_inline)) {
		const Argon<float> x = Argon<float>::Load(at);
		if constexpr (kGain) {
			return multiply_lane<1>(x, input_steps);
		}
		else {
			return x;
		}
	};
	Argon<float> average = Argon<float>::Load(state.average.data());
	Loudest loudest;
	uint32_t write = state.write;
	const uint32_t newest = to.period - 1; // how far back lane 0's newest tap is (held: the stores could alias it)
	// Each loop puts out the eight samples the last worked out, so the first puts silence out, to nowhere
	alignas(16) std::array<int32_t, 8> nowhere; // intentionally not initialized, never read before first write
	int32_t* o = nowhere.data();
	int32_t* next = out;
	Argon<float> first{0.f};
	Argon<float> second{0.f};

	const float* const end = input + n;
	while (input < end) {
		const float* tap = line + ring_back(write, newest); // lane 0's newest, a period less one back
		loudest.take(first);
		loudest.take(second);
		const Argon<float> first_out = multiply_lane<0>(first, scale);
		const Argon<float> second_out = multiply_lane<1>(second, scale);
		scale = scale + scale_step;
		Argon<float> first_taps = taps + glide;
		const Argon<float> x1 = input_at(input) - average;
		Argon<float> far1 = multiply_lane<0>(Argon<float>::Load(tap - 2), first_taps.GetHigh());
		taps = first_taps + glide;
		Argon<float> far2 = multiply_lane<0>(Argon<float>::Load(tap + 2), taps.GetHigh());
		const Argon<int32_t> first_sample = first_out.ConvertTo<int32_t, 31>(); // saturates
		const Argon<int32_t> second_sample = second_out.ConvertTo<int32_t, 31>();
		Argon<float> near1 = multiply_lane<0>(Argon<float>::Load(tap), first_taps.GetLow());
		Argon<float> near2 = multiply_lane<0>(Argon<float>::Load(tap + 4), taps.GetLow());
		// Both fours' taps by turns, so each multiply-accumulate has the other's to issue behind. (GCC copies near2, at
		// the cost of a long wait, if far2's comes before near1's)
		average = multiply_add_lane<0>(average, x1, input_steps);
		far1 = multiply_add_lane<1>(far1, Argon<float>::Load(tap - 3), first_taps.GetHigh());
		near1 = multiply_add_lane<1>(near1, Argon<float>::Load(tap - 1), first_taps.GetLow());
		far2 = multiply_add_lane<1>(far2, Argon<float>::Load(tap + 1), taps.GetHigh());
		near2 = multiply_add_lane<1>(near2, Argon<float>::Load(tap + 3), taps.GetLow());
		far1 = multiply_add_lane<1>(far1, q, bend); // the first's allpass's feedback
		// (what the last loop worked out goes out while that finishes)
		Argon<int32_t>::Load(o).AddSaturate(first_sample).StoreTo(o);
		// Through the allpass, and the input added
		const Argon<float> x2 = input_at(input + 4) - average;
		const Argon<float> q1 = near1 + far1;
		first = q + x1;
		far2 = multiply_add_lane<1>(far2, q1, bend);
		first = multiply_add_lane<0>(first, q1, bend);
		average = multiply_add_lane<0>(average, x2, input_steps);
		Argon<int32_t>::Load(o + 4).AddSaturate(second_sample).StoreTo(o + 4);
		q = near2 + far2;
		second = q1 + x2;
		second = multiply_add_lane<0>(second, q, bend);
		store_ring(line, first, write);
		store_ring(line, second, ring_wrap(write + 4));
		write = ring_wrap(write + 8);
		o = next;
		next += 8;
		input += 8;
	}
	loudest.take(first);
	loudest.take(second);
	const Argon<int32_t> first_sample = multiply_lane<0>(first, scale).ConvertTo<int32_t, 31>();
	const Argon<int32_t> second_sample = multiply_lane<1>(second, scale).ConvertTo<int32_t, 31>();
	Argon<int32_t>::Load(o).AddSaturate(first_sample).StoreTo(o);
	Argon<int32_t>::Load(o + 4).AddSaturate(second_sample).StoreTo(o + 4);
	if ((n & 7) == 0) {
		state.write = write;
		q.StoreTo(state.allpass.data());
		average.StoreTo(state.average.data());
	}
	else {
		// The averages and the q before the last, worked back from the last eight: average = average₋₄ + s·x, with x
		// the input less average₋₄, and y = x + q₋₄ + a·q. Carried round the loop instead, they'd be spilled
		const Argon<float> undo{reciprocal_lane(1.f - towards)};
		const Argon<float> in1 = input_at(input - 8);
		const Argon<float> in2 = input_at(input - 4);
		const Argon<float> average1 = (average - (in2 * towards)) * undo;
		const Argon<float> average0 = (average1 - (in1 * towards)) * undo;
		const Argon<float> middle = multiply_add_lane<1>(second - (in2 - average1), q, bend);
		const Argon<float> before = multiply_add_lane<1>(first - (in1 - average0), middle, bend);
		state.write = ring_wrap(state.write + static_cast<uint32_t>(n)); // n is at most kMaxBlock
		last_four<3>(n, {before, middle, q}).StoreTo(state.allpass.data());
		last_four<3>(n, {average0, average1, average}).StoreTo(state.average.data());
	}
	return loudest.size();
}

/// Render a string as render_string_wide() does, but with nothing coming in, its input's running average faded to
/// nothing, and its taps still (@p coeffs' own): a string ringing on its own, as most of a plucked or struck note is.
/// It works out the same samples, but for the average it leaves out
[[gnu::noinline, PHYSICAL_NO_REORDER]] inline float render_string_ringing(int32_t* out, int32_t n,
                                                                          const OutputLevel& level,
                                                                          const StringCoeffs& coeffs, float* line,
                                                                          StringState& state) {
	const Argon<float> taps = Argon<float>::Load(coeffs.taps.data());
	const ArgonHalf<float> near_taps = taps.GetLow();
	const ArgonHalf<float> far_taps = taps.GetHigh();
	// The output's level for each four of an eight, in a lane each
	ArgonHalf<float> scale = ArgonHalf<float>{level.start} + (ArgonHalf<float>{-1.f, 0.f} * level.step);
	const ArgonHalf<float> scale_step{2.f * level.step};
	const ArgonHalf<float> bend{coeffs.allpass, -coeffs.allpass};
	Argon<float> q = Argon<float>::Load(state.allpass.data());
	Loudest loudest;
	uint32_t write = state.write;
	const uint32_t newest = coeffs.period - 1; // how far back lane 0's newest tap is
	// Each loop puts out the eight samples the last worked out, so the first puts silence out, to nowhere
	alignas(16) std::array<int32_t, 8> nowhere; // intentionally not initialized, never read before first write
	int32_t* o = nowhere.data();
	int32_t* next = out;
	const int32_t* const end = out + n;
	Argon<float> first{0.f};
	Argon<float> second{0.f};
	while (next < end) {
		const float* tap = line + ring_back(write, newest); // lane 0's newest, a period less one back
		const Argon<float> t3 = Argon<float>::Load(tap - 3);
		const Argon<float> t2 = Argon<float>::Load(tap - 2);
		const Argon<float> t1 = Argon<float>::Load(tap - 1);
		const Argon<float> t0 = Argon<float>::Load(tap);
		loudest.take(first);
		loudest.take(second);
		const Argon<float> first_out = multiply_lane<0>(first, scale);
		const Argon<float> second_out = multiply_lane<1>(second, scale);
		Argon<float> far1 = multiply_lane<0>(t2, far_taps);
		Argon<float> near1 = multiply_lane<0>(t0, near_taps);
		scale = scale + scale_step;
		const Argon<int32_t> first_sample = first_out.ConvertTo<int32_t, 31>(); // saturates
		const Argon<int32_t> second_sample = second_out.ConvertTo<int32_t, 31>();
		const Argon<float> u2 = Argon<float>::Load(tap + 2);
		const Argon<float> u0 = Argon<float>::Load(tap + 4);
		const Argon<int32_t> first_there = Argon<int32_t>::Load(o);
		const Argon<int32_t> second_there = Argon<int32_t>::Load(o + 4);
		Argon<float> far2 = multiply_lane<0>(u2, far_taps);
		Argon<float> near2 = multiply_lane<0>(u0, near_taps);
		const Argon<int32_t> first_sum = first_there.AddSaturate(first_sample);
		const Argon<int32_t> second_sum = second_there.AddSaturate(second_sample);
		far1 = multiply_add_lane<1>(far1, t3, far_taps);
		near1 = multiply_add_lane<1>(near1, t1, near_taps);
		const Argon<float> u3 = Argon<float>::Load(tap + 1);
		const Argon<float> u1 = Argon<float>::Load(tap + 3);
		far2 = multiply_add_lane<1>(far2, u3, far_taps);
		near2 = multiply_add_lane<1>(near2, u1, near_taps);
		far1 = multiply_add_lane<1>(far1, q, bend); // the first's allpass's feedback
		first_sum.StoreTo(o);                       // (while that finishes)
		second_sum.StoreTo(o + 4);
		// Through the allpass
		const Argon<float> q1 = near1 + far1;
		far2 = multiply_add_lane<1>(far2, q1, bend);
		first = multiply_add_lane<0>(q, q1, bend);
		q = near2 + far2;
		second = multiply_add_lane<0>(q1, q, bend);
		store_ring(line, first, write);
		store_ring(line, second, ring_wrap(write + 4));
		write = ring_wrap(write + 8);
		o = next;
		next += 8;
	}
	loudest.take(first);
	loudest.take(second);
	const Argon<int32_t> first_sample = multiply_lane<0>(first, scale).ConvertTo<int32_t, 31>();
	const Argon<int32_t> second_sample = multiply_lane<1>(second, scale).ConvertTo<int32_t, 31>();
	Argon<int32_t>::Load(o).AddSaturate(first_sample).StoreTo(o);
	Argon<int32_t>::Load(o + 4).AddSaturate(second_sample).StoreTo(o + 4);
	if ((n & 7) == 0) {
		state.write = write;
		q.StoreTo(state.allpass.data());
	}
	else {
		// The q before the last, worked back from the last eight, as render_string_wide() does
		const Argon<float> middle = multiply_add_lane<1>(second, q, bend);
		const Argon<float> before = multiply_add_lane<1>(first, middle, bend);
		state.write = ring_wrap(state.write + static_cast<uint32_t>(n)); // n is at most kMaxBlock
		last_four<3>(n, {before, middle, q}).StoreTo(state.allpass.data());
	}
	return loudest.size();
}

/// Render a string as render_string_wide() does, but four samples a loop, for periods under kMinWideStringPeriod.
///
/// Those are notes above 3.4 kHz. It takes what render_string_wide() takes and does the same sums, the allpass's
/// feedback added last, so the two agree but for rounding. It also plays loops too short for an allpass (stiff_loop()).
/// The loudest sample it returns takes in the up to 3 samples past @p n that its last loop works out.
template <bool kGain>
[[gnu::noinline]] inline float render_string_narrow(int32_t* out, int32_t n, const OutputLevel& level,
                                                    const float* input, float gain, const StringCoeffs& to,
                                                    const StringCoeffs& from, float* line, StringState& state) {
	// (not const: GetLane() needs it so)
	Argon<float> taps = Argon<float>::Load(from.taps.data());
	const Argon<float> glide = string_glide(n, to, from);
	// The output's level, stepped before each four it scales
	Argon<float> scale{level.start};
	const Argon<float> scale_step{level.step};
	const float towards = average_step(to);
	Argon<float> average = Argon<float>::Load(state.average.data());
	Argon<float> average_before{0.f}; // the averages before that
	Loudest loudest;
	uint32_t write = state.write;
	const uint32_t newest = to.period - 1; // how far back lane 0's newest tap is (held: the stores could alias it)
	// The allpass's weights on q and on the q four before, and its feedback: or just 1 on q, for a loop too short for
	// one
	const bool none = !is_negative_bits(to.allpass - 1.f);
	const ArgonHalf<float> weights{none ? 1.f : to.allpass, none ? 0.f : 1.f};
	const ArgonHalf<float> feedback{none ? 0.f : -to.allpass};
	Argon<float> before{0.f}; // the q before that
	Argon<float> q = Argon<float>::Load(state.allpass.data());

	for (int32_t i = 0; i < n; i += 4) {
		// Lane 0's newest tap, a period less one back
		const float* tap = line + ring_back(write, newest);
		taps = taps + glide;
		// This tap sum isn't shared with the wide loop's, which interleaves two fours' multiply-accumulates on purpose
		// The newest tap's product and the next in one sum, the other two in another, so no chain is longer than two
		Argon<float> near = Argon<float>::Load(tap).Multiply(taps.GetLane<0>());
		Argon<float> far = Argon<float>::Load(tap - 2).Multiply(taps.GetLane<2>());
		near = near.MultiplyAdd(Argon<float>::Load(tap - 1), taps.GetLane<1>());
		far = far.MultiplyAdd(Argon<float>::Load(tap - 3), taps.GetLane<3>());
		before = q;
		q = multiply_add_lane<0>(near + far, before, feedback);
		Argon<float> x = Argon<float>::Load(input + i);
		if constexpr (kGain) {
			x = x * gain;
		}
		x = x - average;
		average_before = average;
		average = average.MultiplyAdd(x, towards);
		Argon<float> y = multiply_add_lane<1>(x, before, weights);
		y = multiply_add_lane<0>(y, q, weights);
		store_ring(line, y, write);
		loudest.take(y);
		scale = scale + scale_step;
		const Argon<int32_t> sample = (y * scale).ConvertTo<int32_t, 31>(); // saturates
		Argon<int32_t>::Load(out + i).AddSaturate(sample).StoreTo(out + i);
		write = ring_wrap(write + 4);
	}
	if (n > 0) {
		state.write = ring_wrap(state.write + static_cast<uint32_t>(n)); // n is at most kMaxBlock
		last_four<2>(n, {before, q}).StoreTo(state.allpass.data());
		last_four<2>(n, {average_before, average}).StoreTo(state.average.data());
	}
	return loudest.size();
}

} // namespace deluge::dsp::fixed::physical
