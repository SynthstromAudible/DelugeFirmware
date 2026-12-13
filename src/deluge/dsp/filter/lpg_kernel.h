/*
 * Copyright © 2026 Mark Adams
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

// The vactrol lowpass gate's arithmetic, kept free of the filter framework so the host specs can run it as is (see
// LpgFilter in lpg.h for how a voice drives it, and tests/spec/lpg_spec.cpp).
//
// A vactrol lowpass gate is a VCA and a lowpass on one control: a light shining on a photoresistor, the cell, whose
// conductance sets both the gain and the cutoff. As the light falls the note gets quieter and darker together, and the
// cell's slowness - quick to light, slower to go dark, and slower still the darker it gets - shapes both.
//
// Here the light is the level the voice would play at (Voice::render's overallOscAmplitude: the volume param with
// everything patched to it, times envelope 1), and the cell is one number per voice, stepped once a render (stepCell).
// Both outputs come from it:
// - the level, which replaces the voice's VCA ramp in its output loop (a substitution: the loop multiplies by a ramp
//   either way), and
// - the cutoff of two one-pole lowpass stages (12 dB/octave, no resonance), its coefficient ramped across the block.
// The knobs: frequency is the brightness with the cell fully lit, resonance the cell's speed (and how steeply the
// cutoff follows it), and morph how much the cell drives the level as well as the cutoff. None of the mappings is exact
// - it's tuned by ear, not to a real gate - so each is the cheapest shape that sounds right.

#include "dsp/core/fast_exp2.h"
#include "dsp/core/integer_log2.h"
#include "util/fixedpoint.h"
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace deluge::dsp::filter::lpg {

constexpr q31_t kOne = 2147483647;
constexpr float kSampleRate = 44100.f;

/// The light that lights the cell fully. Hit by overallOscAmplitude with the volume knob at its default (its neutral
/// value, 2^27, which the VCA's << 2 makes 2^28), envelope 1 at the top and nothing else patched in. The volume path
/// runs hotter than that (to 2^31), so the cell goes past 1: louder notes play louder and brighter.
constexpr float kFullyLit = 268435456.f; // 2^28

/// The cell's response, from the speed knob (the LPF resonance param), as the share of the way to the light it moves
/// in a sample. It goes dark at a rate blended from a fast one (fully lit) and a slow one (dark), weighted by the cell,
/// so a strike drops quickly and then tails off; it lights ten times faster than its fast rate. Exponential in the
/// knob: the slow time constant from 50 ms to 500 ms.
///
/// The knob also sets how steeply the cutoff follows the cell (coefficientForCell): steep when fast, so a pluck's
/// brightness collapses before its level does, gentle when slow, so a long tail stays clear as it rings out.
struct Speed {
	float fastDecay;
	float slowDecay;
	float steepness;

	static constexpr float kSlowSeconds = 0.05f;
	static constexpr float kSlowOctaves = 3.321928f; // log2(10): ten times slower at the top
	static constexpr float kFastOverSlow = 12.f;
	static constexpr float kAttackOverFast = 10.f;
	static constexpr float kSteepnessFast = 0.9f;
	static constexpr float kSteepnessSlow = 0.1f;

	/// knob: q31, 0 (fast) .. 1 (slow)
	static Speed fromKnob(q31_t knob) {
		float s = static_cast<float>(std::max<q31_t>(knob, 0)) * (1.f / 2147483648.f);
		float slow = fast_exp2(-kSlowOctaves * s) * (1.f / (kSlowSeconds * kSampleRate));
		return {.fastDecay = slow * kFastOverSlow,
		        .slowDecay = slow,
		        .steepness = kSteepnessFast + ((kSteepnessSlow - kSteepnessFast) * s)};
	}
};

/// One render's step of the cell towards the light (both relative to fully lit): a straight step, the rate times the
/// render's length, all the way if that's 1 or more. (At the fast end that's within one render, whose ramp smooths it.)
[[gnu::always_inline]] inline float stepCell(float cell, float light, const Speed& speed, int32_t numSamples) {
	if (light == cell) {
		return light;
	}
	float rate = (light >= cell) ? speed.fastDecay * Speed::kAttackOverFast
	                             : speed.slowDecay + (speed.fastDecay - speed.slowDecay) * std::min(cell, 1.f);
	float next = cell + (light - cell) * std::min(rate * static_cast<float>(numSamples), 1.f);
	// Near enough is there: snap, so a cell under a steady light settles and stays put (and never goes denormal)
	return (std::abs(next - light) < 1e-6f) ? light : next;
}

/// Morph ("VCA") sets how much of the level the cell takes over from the plain VCA: none at 0 (a filter only), all of
/// it at the top (a full lowpass gate). The cutoff follows the cell the same way throughout.
/// - levelMix: the cell's share of the level, 1 - (1 - m)^2.
struct Mode {
	float levelMix;
	bool drivesLevel; // levelMix > 0

	/// morph: q31, 0..1
	static Mode fromKnob(q31_t morph) {
		morph = std::max<q31_t>(morph, 0);
		float m = static_cast<float>(morph) * (1.f / 2147483648.f);
		return {.levelMix = m * (2.f - m), .drivesLevel = morph > 0};
	}
};

/// A voice whose gate sets its level rings out after envelope 1 has ended, until the gate's level falls below this:
/// ~-72 dB under fully lit (2^28), in overallOscAmplitude's units
constexpr q31_t kTailFloor = 1 << 16;

/// The LPF frequency param's middle (its neutral value: ~600 Hz, the knob at 25), in Mitchell's log2
constexpr int32_t kFrequencyMiddleLog = mitchellLog2(2000000);
/// The other filters' knob reaches ±5.6 octaves from the middle (~12 Hz to ~29 kHz); the gate's ±4.73 (~23 Hz to
/// 16 kHz). Q31
constexpr q31_t kGateOverKnob = static_cast<q31_t>(4.73 / 5.6 * 2147483648.);

/// Map the knob into the actual output frequency. Max knob is ~16 kHz, min is ~23 Hz
[[gnu::always_inline]] inline float compressFrequency(q31_t frequency) {
	if (frequency <= 0) {
		return 0.f;
	}
	int32_t log = mitchellLog2(static_cast<uint32_t>(frequency));
	int32_t compressed = kFrequencyMiddleLog + multiply_32x32_rshift32((log - kFrequencyMiddleLog) << 1, kGateOverKnob);
	return static_cast<float>(mitchellExp2(compressed));
}

/// The one-pole coefficient a for a cutoff on the frequency param's scale (linear in Hz, 2^26 = 20.2 kHz): the exact a
/// is 1 - exp(-y), y = 2 k theta (theta = pi fc / fs, k = 1.55 placing the pair -3 dB at the cutoff). Here
/// 1 - (1 - y/2)^2: the same at low cutoffs, opening fully (a = 1, the stages transparent) at y = 2, ~9 kHz, where the
/// exact a is 0.86. A multiply-add, a square and no table.
constexpr float kCoefficientPerUnit = 2.f * 1.55377397f * 0.0225f / 1048576.f;
/// The cutoff where the stages are fully open
constexpr float kOpen = 2.f / kCoefficientPerUnit;

[[gnu::always_inline]] inline q31_t coefficientForFrequency(float frequency) {
	float t = std::max(1.f - (frequency * (0.5f * kCoefficientPerUnit)), 0.f);
	return static_cast<q31_t>((1.f - (t * t)) * 2147483520.f); // the largest float under 2^31
}

/// The coefficient for a cell: the knob's cutoff scaled by the cell, bent towards the cell squared by the speed's
/// steepness, so the lowpass closes further below the note as the level falls
[[gnu::always_inline]] inline q31_t coefficientForCell(float cell, float knobFrequency, float steepness) {
	float cutoff = knobFrequency * cell * (1.f + (steepness * (cell - 1.f)));
	return coefficientForFrequency(cutoff);
}

/// The level for a cell is the plain VCA's (vcaLevel, the light) blended with the
/// cell's by the mode's levelMix. filter-only leaves the level untouched.
[[gnu::always_inline]] inline q31_t levelForCell(float cell, q31_t vcaLevel, const Mode& mode) {
	if (!mode.drivesLevel) {
		return vcaLevel;
	}
	float level = static_cast<float>(vcaLevel) + mode.levelMix * (cell * kFullyLit - static_cast<float>(vcaLevel));
	return static_cast<q31_t>(std::min(level, 2147483520.f)); // the largest float under 2^31 (and it's never < 0)
}

/// A light (overallOscAmplitude) relative to fully lit
[[gnu::always_inline]] inline float lightFor(q31_t level) {
	return static_cast<float>(std::max<q31_t>(level, 0)) * (1.f / kFullyLit);
}

struct Poles {
	q31_t y1;
	q31_t y2;
};

/// One filter stage
[[gnu::always_inline]] inline q31_t stage(q31_t y, q31_t x, q31_t a) {
	return y + (multiply_32x32_rshift32(x - y, a) << 1);
}

/// The gate a sample at a time for a voice's output loop to run inside its own (one load and store a sample for the
/// filter and the VCA together).
/// this is mostly to make it *very* fast with fm and complex synths
struct Running {
	Poles left;
	Poles right;
	q31_t a;
	q31_t aIncrement;

	[[gnu::always_inline]] q31_t mono(q31_t x) {
		a += aIncrement;
		left.y1 = stage(left.y1, x >> 1, a);
		left.y2 = stage(left.y2, left.y1, a);
		return left.y2;
	}
	[[gnu::always_inline]] void stereo(q31_t& l, q31_t& r) {
		a += aIncrement;
		left.y1 = stage(left.y1, l >> 1, a);
		right.y1 = stage(right.y1, r >> 1, a);
		left.y2 = stage(left.y2, left.y1, a);
		right.y2 = stage(right.y2, right.y1, a);
		l = left.y2;
		r = right.y2;
	}
};

/// The VCA on the gate's half-scale output: the voice's level ramp (as Voice::render's other output loops apply it,
/// smmulr and a shift) with one more bit of shift for the half scale. |y| <= 2^30 (+1 LSB below) and level <= 2^31 - 1
/// keep the result inside q31: no wraparound even at full scale.
[[gnu::always_inline]] inline q31_t applyLevel(q31_t y, q31_t level) {
	return multiply_32x32_rshift32_rounded(y, level) << 2;
}

/// A voice's mono output loop with the gate in it
template <typename Write>
[[gnu::always_inline]] inline void renderMonoOutput(const q31_t* in, const q31_t* end, Running& gate, q31_t level,
                                                    q31_t levelIncrement, Write&& write) {
	Running local = gate;
	do {
		q31_t y = local.mono(*in);
		level += levelIncrement;
		write(applyLevel(y, level));
	} while (++in != end);
	gate = local;
}

/// The same for interleaved stereo (stereo unison): write(left, right)
template <typename Write>
[[gnu::always_inline]] inline void renderStereoOutput(const q31_t* in, const q31_t* end, Running& gate, q31_t level,
                                                      q31_t levelIncrement, Write&& write) {
	Running local = gate;
	do {
		q31_t l = in[0];
		q31_t r = in[1];
		local.stereo(l, r);
		level += levelIncrement;
		write(applyLevel(l, level), applyLevel(r, level));
		in += 2;
	} while (in != end);
	gate = local;
}

/// The gate's stages alone, in place and back at full scale, for a voice that clips: its own output loops then apply
/// the level (the gate's) and the saturation, as they would after any other filter. Mono, or interleaved stereo
inline void renderInPlace(q31_t* sample, q31_t* end, Running& gate, bool stereo) {
	Running local = gate;
	if (stereo) {
		do {
			local.stereo(sample[0], sample[1]);
			sample[0] = add_saturate(sample[0], sample[0]);
			sample[1] = add_saturate(sample[1], sample[1]);
			sample += 2;
		} while (sample != end);
	}
	else {
		do {
			q31_t y = local.mono(*sample);
			*sample = add_saturate(y, y);
		} while (++sample != end);
	}
	gate = local;
}

} // namespace deluge::dsp::filter::lpg
