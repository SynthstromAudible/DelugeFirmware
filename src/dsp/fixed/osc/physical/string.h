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
/// that makes up a high note's loss keeps going. So whatever an exciter puts in, its area comes back out again spread
/// over the next period (StringState::cancel): a constant for exactly a period is a DC and nothing at any of the
/// string's harmonics. Nothing's measured and fed back, so there's nothing to go unstable.
///
/// A stiff string's overtones run sharp of the harmonics, more the higher they go. A first order allpass in the loop
/// (stiff_loop()) does that: its delay's longest at 0 Hz, falling towards 1 sample at Nyquist, so the higher a
/// partial, the shorter its trip round and the sharper it is. The line's taps are moved in by the allpass's delay at
/// the fundamental, so that stays in tune. Its recursion runs four samples at a time (render_string_wide()).
namespace deluge::dsp::fixed::physical {

/// How far sharp a string plucked or struck at kStringStretchLevel starts: a harder one pulls it tighter, so higher,
/// and it settles back as it rings out (part.cpp's string_stretch()). Never past twice this. A sustained exciter
/// (noise, pitched, pulsed), which drives it evenly, leaves it at pitch. To be tuned by ear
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

/// sin(π / @p loop) for a legal loop, by its Taylor series to x^7. π / loop is at most π/5, so the series' error is
/// under a float's last bit. It's a polynomial after NEON's reciprocal, so it doesn't hold the A9 up as a divide and
/// std::sin would
[[gnu::always_inline]] inline float sin_pi_over(float loop) {
	const float x = reciprocal_lane(loop) * 3.14159265f;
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
/// With an allpass (stiff_loop()), @p loop is the whole loop's period at the fundamental, taps and allpass: that's what
/// the fundamental's response, the tone's limit and the T60 go by (the allpass passes everything at a gain of 1)
[[gnu::always_inline]] inline StringCoeffs string_coeffs_on(float period, uint32_t whole, float damping, float tone,
                                                            float loop, float allpass, float allpass2 = 0.f) {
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
	// sin(ω/2) = sin(π / loop) (sin_pi_over()), then the angle's doubled and tripled
	const float s = sin_pi_over(loop);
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
	StringCoeffs coeffs{.taps = {},
	                    .period = whole,
	                    .period_samples = period,
	                    .loop_samples = loop,
	                    .allpass = allpass,
	                    .allpass2 = allpass2};
	(shape * gain).StoreTo(coeffs.taps.data());
	return coeffs;
}

/// atan(@p t), to about 1e-5
[[gnu::always_inline]] inline float string_atan(float t) {
	const bool big = std::abs(t) > 1.f;
	const float x = big ? reciprocal_lane(t) : t;
	const float x2 = x * x;
	// A minimax polynomial in x² (Horner's rule), times x
	float poly = -0.0117212f;
	for (const float c : {0.05265332f, -0.11643287f, 0.19354346f, -0.33262347f, 0.99997726f}) {
		poly = (poly * x2) + c;
	}
	const float near = x * poly;
	if (!big) {
		return near;
	}
	return (t > 0.f ? 1.57079633f : -1.57079633f) - near;
}

/// How stiff a string is at the top of its shape knob (stiff_loop()), its bottom 0, its overtones exactly harmonic and
/// no allpass. The stiffness is about the same from kStiffestLoop's pitch up to 1 kHz or so, less above, and none from
/// somewhere between 2 and 6 kHz, the stiffer the higher; below kStiffestLoop's pitch it bends more of its partials,
/// its lowest less. At 0.15 (0.3 of the knob) the 2nd, 3rd and 4th harmonics are about 1.7, 4.3 and 7.5 cents sharp,
/// the 8th 22; at 0.1 a third of that, at 0.2 over twice; at 0.5, 41, 81 and 113
inline constexpr float kMaxStringStiffness = 0.5f;

/// The longest loop whose first allpass stiff_loop() works out from the loop's own pitch: 44100 / 130.81 samples (C3,
/// 130.81 Hz). Longer loops keep C3's first allpass and may add a second.
///
/// One allpass bends a string's partials sharp up to a point. Above that point it spaces them evenly again, as a
/// harmonic series of their own. From C3 up, that point falls among the partials the ear hears apart. On a lower note
/// it would fall among the lowest partials, and the rest of the note would sound plain.
///
/// So below C3 the first allpass stays as it is at C3. A second allpass takes the rest of the delay that one allpass
/// would have had, which is the bend of the lowest partials. The second bends the partials from the lowest up to C3's.
/// Together the two bend as far in all as one would.
inline constexpr float kStiffestLoop = 44100.f / 130.81f;

/// An undamped string's tone (string_coeffs(): 1 the brightest, its overtones ringing as long as its fundamental; 0
/// the darkest). It darkens from there to 0 in a straight line across the damping's menu (part.cpp), so even the
/// longest-ringing string mellows as it goes
inline constexpr float kUndampedStringTone = 0.8f;

/// A loop of @p loop samples (legal), made @p stiffness stiff (kMaxStringStiffness): its taps' period, and the
/// allpasses' coefficients (0 for none)
struct StiffLoop {
	float period;
	float allpass;
	float allpass2 = 0.f;
};

/// Work out the allpasses that make a loop sound stiff, and the taps' period that keeps its fundamental in tune.
///
/// @param loop The loop's period in samples, legal (legal_string_period()).
/// @param stiffness 0 to kMaxStringStiffness.
///
/// The allpass is y = a·x + x₋₁ − a·y₋₁. Let K = (1 − a) / (1 + a). The allpass delays a frequency ω by
/// 2·atan(K·tan(ω/2)) / ω samples. That is K samples at 0 Hz and 1 at Nyquist, so with K over 1 the delay falls as the
/// frequency rises.
///
/// Choosing K = stiffness / tan(π / loop) delays the fundamental by 2·atan(stiffness) / ω. Harmonic k's delay depends
/// on K·tan(k·ω/2), which is about k·stiffness at any pitch. So the overtones are the same number of cents sharp at
/// every pitch. Near Nyquist the tangent warps, so the top notes' overtones are less sharp.
///
/// Limits:
/// - K is held to loop − kMinStringPeriod. The allpass delays the fundamental by at most K, so the taps are never
///   nearer than kMinStringPeriod.
/// - Where that limit or the stiffness leaves K at 1 or less, which happens on the top notes, there is no allpass.
/// - On loops longer than kStiffestLoop, K stays at kStiffestLoop's. A second allpass takes the rest of
///   stiffness / tan(π / loop), within what is left of the limit. It exists only if that rest is over 1, so from
///   kStiffestLoop's pitch up there is no second.
///
/// Returns the taps' period, which is the loop less both allpasses' delay at the fundamental, and each allpass's
/// coefficient, 0 for none.
[[gnu::always_inline]] inline StiffLoop stiff_loop(float loop, float stiffness) {
	// tan(π / kStiffestLoop): its Taylor series to x^5, the error far below a float's
	constexpr float kStiffestX = 3.14159265f / kStiffestLoop;
	constexpr float kStiffestTangent =
	    kStiffestX * (1.f + ((kStiffestX * kStiffestX) * ((1.f / 3.f) + ((kStiffestX * kStiffestX) * (2.f / 15.f)))));
	// tan(π / loop) from sin(π / loop) (sin_pi_over())
	const float sine = sin_pi_over(loop);
	const float tangent = sine * neon::reciprocal_sqrt<2>(Argon<float>{1.f - (sine * sine)}).GetLane<0>();
	const float most = loop - static_cast<float>(kMinStringPeriod);
	// The coefficient for a delay of K at 0 Hz
	const auto coefficient = [](float k) { return (1.f - k) * reciprocal_lane(1.f + k); };
	// K with no limit: what one allpass alone would need
	const float whole_k = stiffness * reciprocal_lane(tangent);
	// K, as for kStiffestLoop below its pitch
	const float k =
	    Argon<float>{stiffness
	                 * neon::reciprocal<2>(Argon<float>{tangent}.Max(Argon<float>{kStiffestTangent})).GetLane<0>()}
	        .Min(Argon<float>{most})
	        .GetLane<0>();
	if (!(k > 1.f)) {
		return {.period = loop, .allpass = 0.f};
	}
	// The second's: the rest, below kStiffestLoop's pitch (0 above), within what's left of the loop
	const float rest = Argon<float>{whole_k - k}.Min(Argon<float>{most - k}).GetLane<0>();
	// Each delays the fundamental by 2·atan(K·tan(π / loop)) / (2π / loop)
	float turns = string_atan(k * tangent);
	float second = 0.f;
	if (rest > 1.f) {
		second = coefficient(rest);
		turns += string_atan(rest * tangent);
	}
	return {.period = loop - (turns * loop * 0.31830989f), .allpass = coefficient(k), .allpass2 = second};
}

/// A string's coefficients (string_coeffs_on()), its taps on their own period's whole, @p stiffness stiff
[[gnu::always_inline]] inline StringCoeffs string_coeffs(float period, float damping, float tone,
                                                         float stiffness = 0.f) {
	const float loop = legal_string_period(period);
	const StiffLoop stiff = stiff_loop(loop, stiffness);
	return string_coeffs_on(stiff.period, static_cast<uint32_t>(stiff.period), damping, tone, loop, stiff.allpass,
	                        stiff.allpass2);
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

/// A string struck or plucked along its length: each of @p n samples (rounded up to 4) of @p input, x, becomes
/// (x − x @p delay samples before) · @p scale, in place. Striking at p of the way along takes out the harmonics with
/// a node there, every 1/p-th; the scale keeps it about as loud (1/√2 for a bright excitation, the comb doubling the
/// power on average).
///
/// The samples it needs from earlier blocks are kept in @p line, kCombOffset ahead of where the string writes
/// (state.h). An unprimed comb first clears the kCombMaxDelay samples just before where its history goes. The line can
/// hold an old note's samples there. The comb runs while an excitation comes in. Once running, it runs on while the
/// excitation's area is still being taken back out (cancel_dc()), and for its delay after that (part.cpp's
/// prepare_string_comb()). A string left ringing on its own costs nothing more
inline void comb_excitation(float* input, int32_t n, uint32_t delay, float scale, float* line, StringState& state) {
	// Sample i of the block's kept at history + i, wrapped: below kStringLength + kCombOffset + kMaxBlock, so under
	// 2·kStringLength, as ring_wrap() needs
	const uint32_t history = state.write + kCombOffset;
	if (!state.comb.primed) {
		zero_ring(line, ring_wrap(history - kCombMaxDelay), kCombMaxDelay);
		state.comb.primed = true;
	}
	const Argon<float> scale_vector{scale};
	for (int32_t i = 0; i < n; i += 4) {
		const uint32_t at = ring_wrap(history + static_cast<uint32_t>(i));
		const Argon<float> x = Argon<float>::Load(input + i);
		store_ring(line, x, at); // first, so a delay under 4 reads lanes just stored
		const Argon<float> before = Argon<float>::Load(line + ring_back(at, delay));
		((x - before) * scale_vector).StoreTo(input + i);
	}
}

/// The excitation's area, @p n samples of @p input, taken back out over the next period: @p state's cancel, moved on
/// to take in this block's input, if @p excited, and to the end of this block. Returns what to add to every sample of
/// the block for it (over the block, as near as that gets: the period's end needn't fall at a block's).
///
/// @p excited says whether the exciter wrote @p input this block. A block of zeros mustn't be taken in as one: that
/// would spread what's still to come out over a whole new period every block, and it would never all be out.
[[gnu::always_inline]] inline float cancel_dc(const float* input, int32_t n, const StringCoeffs& coeffs,
                                              StringState& state, bool excited) {
	if (excited) {
		Argon<float> sum{0.f};
		int32_t i = 0;
		for (; i + 4 <= n; i += 4) {
			sum = sum + Argon<float>::Load(input + i);
		}
		ArgonHalf<float> halves = sum.GetLow().PairwiseAdd(sum.GetHigh());
		float area = halves.PairwiseAdd(halves).GetLane<0>();
		for (; i < n; i++) {
			area += input[i];
		}
		// What's still to come out of the last, with this block's, all over the next period
		const float outstanding = (state.cancel * state.cancel_left) + area;
		state.cancel = outstanding * reciprocal_lane(coeffs.loop_samples);
		state.cancel_left = coeffs.loop_samples;
	}
	const float now = Argon<float>{state.cancel_left}.Min(Argon<float>{static_cast<float>(n)}).GetLane<0>();
	state.cancel_left -= now;
	return -state.cancel * now * reciprocal_lane(static_cast<float>(n));
}

/// A first order allpass run four samples at a time, for a stiff string's loop (render_string_wide()).
///
/// One sample at a time it is y = a·u + q₋₁, then q = u − a·y. Unrolled over four samples, each output is a fixed mix
/// of the four inputs, plus the q carried in from the four before.
/// - The mix: column j holds input j's weights. That is a on the diagonal, and (1 − a²)·(−a)^(d − 1) at d rows below.
/// - The carried q is the last q of the four before. Output lane i takes it times (−a)^i.
///
/// Each lane's new q, u − a·y, comes from the same mix. Lane 3's is carried on to the next four. So only two steps wait
/// on the four before, each one multiply-accumulate with the carried q: one for the outputs, one for the new q.
struct FourAllpass {
	Argon<float> column0;    ///< The mix's column 0: input 0's weights in the four outputs
	Argon<float> column1;    ///< Input 1's
	Argon<float> column2;    ///< Input 2's
	Argon<float> column3;    ///< Input 3's
	Argon<float> carried;    ///< What output lane i takes the carried q times: (−a)^i
	Argon<float> carried_on; ///< What lane i's new q takes the carried q times: (−a)^(i + 1)
	float m;                 ///< −a
	/// The allpass's q after each of the last four samples run: lane i holds the q after lane i's sample. Every lane
	/// holds the q it started from until the first run
	Argon<float> carry;
	Argon<float> carry_first; ///< The same after an eight's first four

	/// Coefficient @p a, its q as of the last sample before @p state
	[[gnu::always_inline]] FourAllpass(float a, float state) : m{-a}, carry{state}, carry_first{state} {
		const float m2 = m * m;
		const float m3 = m2 * m;
		const float d = 1.f - (a * a);
		column0 = Argon<float>{a, d, d * m, d * m2};
		column1 = Argon<float>{0.f, a, d, d * m};
		column2 = Argon<float>{0.f, 0.f, a, d};
		column3 = Argon<float>{0.f, 0.f, 0.f, a};
		carried = Argon<float>{1.f, m, m2, m3};
		carried_on = Argon<float>{m, m2, m3, m2 * m2};
	}
	/// The mix of four inputs @p u, without the state carried in
	[[gnu::always_inline]] Argon<float> mix(Argon<float> u) {
		Argon<float> low = column0.Multiply(u.GetLane<0>());
		Argon<float> high = column2.Multiply(u.GetLane<2>());
		low = low.MultiplyAdd(column1, u.GetLane<1>());
		high = high.MultiplyAdd(column3, u.GetLane<3>());
		return low + high;
	}
	/// Four inputs @p u, @p part their mix(), through it, its state carried on
	[[gnu::always_inline]] Argon<float> run(Argon<float> u, Argon<float> part) {
		const Argon<float> next = u.MultiplyAdd(part, m);
		const Argon<float> y = part.MultiplyAdd(carried, carry.GetLane<3>());
		carry = next.MultiplyAdd(carried_on, carry.GetLane<3>());
		return y;
	}
	/// Its q as of a block's @p last sample: the last four or eight are worked out whole, on past the block's end
	[[gnu::always_inline]] float at(uint32_t last, bool wide) const {
		const Argon<float> held = (wide && (last & 4) == 0) ? carry_first : carry;
		alignas(16) std::array<float, 4> lanes{};
		held.StoreTo(lanes.data());
		return lanes[last & 3];
	}
};

/// One of the loop's two allpasses: its coefficient @p a from the string's coefficients, and its q @p state.
///
/// A coefficient of 0 there means the string has no such allpass (stiff_loop()). The loop runs one all the same, with
/// coefficient 1 from a q of 0. That passes every sample through just as it came: each output is its input plus the q
/// before, and each new q is the input less the output, which is 0 again. (Coefficient 0 wouldn't do: as an allpass
/// that is a sample's delay.) So every string runs the same loop, however stiff, and an allpass that starts up starts
/// from silence.
[[gnu::always_inline]] inline FourAllpass loop_allpass(float a, float state) {
	const bool none = is_zero_bits(a);
	return FourAllpass{none ? 1.f : a, none ? 0.f : state};
}

/// What a string's taps move by every four samples: from @p from's to @p to's over @p n samples, so the four holding
/// the block's last sample are @p to's own. Exactly 0 when @p from is @p to, for n > 0
[[gnu::always_inline]] inline Argon<float> string_glide(int32_t n, const StringCoeffs& to, const StringCoeffs& from) {
	const auto steps = static_cast<float>((n + 3) / 4);
	return (Argon<float>::Load(to.taps.data()) - Argon<float>::Load(from.taps.data()))
	       * neon::reciprocal<2>(Argon<float>{steps});
}

/// Four samples @p y, times @p level, added to what's at @p o, in Q31. @p y itself, unscaled, is taken into @p highest
/// and @p lowest
[[gnu::always_inline]] inline void emit_string(Argon<float> y, Argon<float> level, int32_t* o, Argon<float>& highest,
                                               Argon<float>& lowest) {
	const Argon<int32_t> sample = (y * level).ConvertTo<int32_t, 31>(); // saturates
	Argon<int32_t>::Load(o).AddSaturate(sample).StoreTo(o);
	highest = highest.Max(y);
	lowest = lowest.Min(y);
}

/// Move @p state on past a block of @p n samples, and keep the allpasses' state as of its last sample. An allpass the
/// string has none of leaves 0 (loop_allpass()). @p wide says whether the block ran eight samples a loop
[[gnu::always_inline]] inline void finish_string(StringState& state, int32_t n, bool wide, const FourAllpass& allpass,
                                                 const FourAllpass& allpass2) {
	state.write = ring_wrap(state.write + static_cast<uint32_t>(n)); // n is at most kMaxBlock
	// The last four or eight are worked out whole, on past the block's end (the next block writes over them in the
	// line): the allpasses' state is as of the block's last sample, in whichever four that's in
	if (n > 0) {
		const auto last = static_cast<uint32_t>(n - 1);
		state.allpass = allpass.at(last, wide);
		state.allpass2 = allpass2.at(last, wide);
	}
}

/// The size of the loudest sample between @p highest and @p lowest, full scale 1
[[gnu::always_inline]] inline float string_loudest(Argon<float> highest, Argon<float> lowest) {
	ArgonHalf<float> top = highest.GetLow().PairwiseMax(highest.GetHigh());
	top = top.PairwiseMax(top);
	ArgonHalf<float> bottom = lowest.GetLow().PairwiseMin(lowest.GetHigh());
	bottom = bottom.PairwiseMin(bottom);
	return std::max<float>(top.GetLane<0>(), -bottom.GetLane<0>());
}

/// Render @p n samples of a string, added into @p out (Q31), eight samples a loop, and return their loudest sample's
/// size, full scale 1.
///
/// That size takes in the whole of any peak in the block. It also takes in the up to 7 samples past @p n that the last
/// loop works out. What's left of a pluck's or a strike's DC is some 40 dB below it, so the DC hardly counts.
///
/// A string plays through this for periods from kMinWideStringPeriod up, and through render_string_narrow() below
/// that. The eight samples are two vectors whose chains of multiply-accumulates interleave. The A9's NEON unit issues
/// in order, so one chain on its own leaves it waiting. Every tap of the second vector must be far enough back not to
/// need the first, and kMinWideStringPeriod is where that starts.
///
/// Every string plays through the one loop, so a string costs the same however it's set. The loop always does all
/// that the fullest string needs:
/// - It adds to @p out. A caller with nothing there yet clears it first.
/// - It adds @p input in. With no excitation, the caller passes zeros.
/// - Its taps step from @p from's to @p to's. With no glide they step by exactly 0.
/// - It runs through both of @p to's allpasses. One the string has none of passes its samples through as they came
///   (loop_allpass()).
///
/// @param level What the output's scaled by (common.h's OutputLevel): a step every four samples, from the first four
///        on. Only the output is: the line, and the loudest sample returned, are the string's own.
/// @param input The excitation: floats, gain applied, or zeros for none.
/// @param to The block's coefficients. Its taps are those for the block's last four samples.
/// @param from The taps as they were just before the block. Pass @p to itself for no glide.
/// @param line The string's delay line, kStringFront floats into its kStringStorage.
/// @param excited Whether @p input holds an excitation and not zeros. Only cancel_dc() reads it.
/// @param cancels_dc Whether to take the excitation's area back out here (cancel_dc()). If false, the caller has
///        already done it, into @p input, so the comb (comb_excitation()) can treat that like the rest of the input.
///
/// @p out and @p input need room for the block rounded up to 8.
///
/// The allpasses (stiff_loop()): the taps' sum u goes through the first, then the second, and then the input is added.
/// An allpass is y = a·u + q₋₁, then q = u − a·y. Its q as of the block's last sample is kept in @p state.
///
/// The glide: the taps move in a straight line from @p from's to @p to's, a step every four samples. So a moving period
/// moves smoothly, not a block at a time. Both sets of taps must sit on the same whole period (string_coeffs_on()).
/// Each step's taps are a mix of two filters whose gain is never above 1, so the mix's gain is never above 1 either.
/// When @p from is @p to, the step is exactly 0 and the taps stay as they are.
[[gnu::noinline]] inline float render_string_wide(int32_t* out, int32_t n, const OutputLevel& level, const float* input,
                                                  const StringCoeffs& to, const StringCoeffs& from, float* line,
                                                  StringState& state, bool excited, bool cancels_dc) {
	// (not const: GetLane() needs it so)
	Argon<float> taps = Argon<float>::Load(from.taps.data());
	const Argon<float> glide = string_glide(n, to, from);
	// The excitation's area coming back out (cancel_dc())
	const Argon<float> dc{cancels_dc ? cancel_dc(input, n, to, state, excited) : 0.f};
	// The output's level, stepped before each four it scales
	Argon<float> scale{level.start};
	const Argon<float> scale_step{level.step};
	Argon<float> highest{-1e30f};
	Argon<float> lowest{1e30f};
	uint32_t write = state.write;
	const uint32_t newest = to.period - 1; // how far back lane 0's newest tap is (held: the stores could alias it)
	FourAllpass allpass = loop_allpass(to.allpass, state.allpass);
	FourAllpass allpass2 = loop_allpass(to.allpass2, state.allpass2);

	const int32_t loops = static_cast<int32_t>((static_cast<uint32_t>(n) + 7) / 8);
	for (int32_t i = 0; i < loops; i++) {
		// Lane 0's newest tap, a period less one back
		const float* tap = line + ring_back(write, newest);
		const float* x = input + (8 * i);
		int32_t* o = out + (8 * i);
		// The two vectors' taps, a step apart (not const: GetLane() needs it so)
		Argon<float> first_taps = taps + glide;
		Argon<float> second_taps = first_taps + glide;
		taps = second_taps;
		// Both vectors' taps, a step of each in turn, so each multiply-accumulate has the other's to issue behind
		Argon<float> near1 = dc.MultiplyAdd(Argon<float>::Load(tap), first_taps.GetLane<0>());
		Argon<float> near2 = dc.MultiplyAdd(Argon<float>::Load(tap + 4), second_taps.GetLane<0>());
		Argon<float> far1 = Argon<float>::Load(tap - 2).Multiply(first_taps.GetLane<2>());
		Argon<float> far2 = Argon<float>::Load(tap + 2).Multiply(second_taps.GetLane<2>());
		near1 = near1.MultiplyAdd(Argon<float>::Load(tap - 1), first_taps.GetLane<1>());
		near2 = near2.MultiplyAdd(Argon<float>::Load(tap + 3), second_taps.GetLane<1>());
		far1 = far1.MultiplyAdd(Argon<float>::Load(tap - 3), first_taps.GetLane<3>());
		far2 = far2.MultiplyAdd(Argon<float>::Load(tap + 1), second_taps.GetLane<3>());
		// Both mixes first, then the carried state through the two in turn
		const Argon<float> u1 = near1 + far1;
		const Argon<float> u2 = near2 + far2;
		const Argon<float> part1 = allpass.mix(u1);
		const Argon<float> part2 = allpass.mix(u2);
		Argon<float> first = allpass.run(u1, part1);
		allpass.carry_first = allpass.carry;
		Argon<float> second = allpass.run(u2, part2);
		// The second's mix of the first's four is all that waits on it; then its own state
		const Argon<float> mixed1 = allpass2.mix(first);
		first = allpass2.run(first, mixed1);
		allpass2.carry_first = allpass2.carry;
		const Argon<float> mixed2 = allpass2.mix(second);
		second = allpass2.run(second, mixed2);
		first = first + Argon<float>::Load(x);
		second = second + Argon<float>::Load(x + 4);
		store_ring(line, first, write);
		store_ring(line, second, ring_wrap(write + 4));
		const Argon<float> first_scale = scale + scale_step;
		scale = first_scale + scale_step;
		emit_string(first, first_scale, o, highest, lowest);
		emit_string(second, scale, o + 4, highest, lowest);
		write = ring_wrap(write + 8);
	}
	finish_string(state, n, true, allpass, allpass2);
	return string_loudest(highest, lowest);
}

/// Render a string as render_string_wide() does, but four samples a loop, for periods under kMinWideStringPeriod.
///
/// Those are notes above 4.9 kHz. It takes what render_string_wide() takes and does the same sums in the same order.
/// The loudest sample it returns takes in the up to 3 samples past @p n that its last loop works out.
[[gnu::noinline]] inline float render_string_narrow(int32_t* out, int32_t n, const OutputLevel& level,
                                                    const float* input, const StringCoeffs& to,
                                                    const StringCoeffs& from, float* line, StringState& state,
                                                    bool excited, bool cancels_dc) {
	// (not const: GetLane() needs it so)
	Argon<float> taps = Argon<float>::Load(from.taps.data());
	const Argon<float> glide = string_glide(n, to, from);
	// The excitation's area coming back out (cancel_dc())
	const Argon<float> dc{cancels_dc ? cancel_dc(input, n, to, state, excited) : 0.f};
	// The output's level, stepped before each four it scales
	Argon<float> scale{level.start};
	const Argon<float> scale_step{level.step};
	Argon<float> highest{-1e30f};
	Argon<float> lowest{1e30f};
	uint32_t write = state.write;
	const uint32_t newest = to.period - 1; // how far back lane 0's newest tap is (held: the stores could alias it)
	FourAllpass allpass = loop_allpass(to.allpass, state.allpass);
	FourAllpass allpass2 = loop_allpass(to.allpass2, state.allpass2);

	const int32_t loops = static_cast<int32_t>((static_cast<uint32_t>(n) + 3) / 4);
	for (int32_t i = 0; i < loops; i++) {
		// Lane 0's newest tap, a period less one back
		const float* tap = line + ring_back(write, newest);
		taps = taps + glide;
		// This tap sum isn't shared with the wide loop's, which interleaves two fours' multiply-accumulates on purpose
		// The newest tap's product and the next in one sum, the other two in another, so no chain is longer than two
		Argon<float> near = dc.MultiplyAdd(Argon<float>::Load(tap), taps.GetLane<0>());
		Argon<float> far = Argon<float>::Load(tap - 2).Multiply(taps.GetLane<2>());
		near = near.MultiplyAdd(Argon<float>::Load(tap - 1), taps.GetLane<1>());
		far = far.MultiplyAdd(Argon<float>::Load(tap - 3), taps.GetLane<3>());
		const Argon<float> u = near + far;
		Argon<float> y = allpass.run(u, allpass.mix(u));
		y = allpass2.run(y, allpass2.mix(y));
		y = y + Argon<float>::Load(input + (4 * i));
		store_ring(line, y, write);
		scale = scale + scale_step;
		emit_string(y, scale, out + (4 * i), highest, lowest);
		write = ring_wrap(write + 4);
	}
	finish_string(state, n, false, allpass, allpass2);
	return string_loudest(highest, lowest);
}

} // namespace deluge::dsp::fixed::physical
