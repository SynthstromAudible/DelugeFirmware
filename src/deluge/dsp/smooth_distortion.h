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

#include "dsp/core/fast_exp2.h"
#include <algorithm>
#include <argon.hpp>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>

/// @file
/// The smooth distortions: saturation, bitcrush and decimation, each continuous along its knob, for a sound, kit,
/// audio clip or song whose DistortionMode is SMOOTH (the legacy ones stay for files that use them, see
/// ModControllableAudio::distortionMode). All work on q31 audio in place.
///
/// - Saturation: a soft clip, a fixed polynomial curve after a gain that rises with the knob, its ceiling falling a
///   little as it does, so it goes from almost clean to dense without getting much louder or quieter.
/// - Bitcrush: mu-law style. Each octave of level gets the same number of steps (a float's bits rounded to a grid),
///   so it crushes a quiet signal as much as a loud one. The knob takes the steps an octave from 16 down to 1, any
///   number in between, and raises the floor below which everything is one step, ending near a gate.
/// - Decimation: sample and hold at a rate from the full 44.1 kHz down to 172 Hz, any rate in between, so it aliases.
namespace deluge::dsp::smooth {

/// An unpatched param's value as how far along its knob it is, 0 to 1 (0 being off)
[[nodiscard]] inline float knob(int32_t value) {
	return static_cast<float>(static_cast<uint32_t>(value) ^ 0x80000000u) * 0x1p-32f;
}

/// 2^n as a float, exactly, for -126 <= n <= 127
[[nodiscard]] constexpr float exp2i(int32_t n) {
	return std::bit_cast<float>(static_cast<uint32_t>(n + 127) << 23);
}

/// floor(log2(x)) for a positive normal float
[[nodiscard]] constexpr int32_t octaveOf(float x) {
	return static_cast<int32_t>((std::bit_cast<uint32_t>(x) >> 23) & 0xFF) - 127;
}

/// Where each of a vector's 4 lanes sits, in frames, for 1 or 2 interleaved channels. Counted from 1: a ramp over a
/// render reaches its end at the last frame, not after it
struct Lanes {
	Argon<float> frames;   ///< mono {1, 2, 3, 4}, stereo {1, 1, 2, 2}
	float framesPerVector; ///< 4 mono, 2 stereo

	explicit Lanes(size_t channels)
	    : frames{channels == 2 ? Argon<float>{1.f, 1.f, 2.f, 2.f} : Argon<float>{1.f, 2.f, 3.f, 4.f}},
	      framesPerVector{channels == 2 ? 2.f : 4.f} {}
};

namespace saturation {

/// Gain into the curve at the top of the knob, in octaves: 2^5, 30 dB
constexpr float kDriveOctaves = 5.f;

/// The curve's coefficients: (15z - 10z³ + 3z⁵) / 8
constexpr float kC1 = 15.f / 8.f;
constexpr float kC3 = -10.f / 8.f;
constexpr float kC5 = 3.f / 8.f;

/// The curve, for z already clamped to [-1, 1]: slope kC1 at 0, and flat (in value, slope and curvature) at ±1, where
/// it meets the clamp. No antialiasing: below the clamp it adds nothing above the fifth harmonic, and the join is
/// smooth enough that what it adds there is small.
template <typename T>
[[gnu::always_inline]] inline T curve(T z) {
	const T z2 = z * z;
	return z * (T{kC1} + z2 * (T{kC3} + z2 * kC5));
}

/// The output trim, in octaves down, for a drive d: kTrim1 d + kTrim2 d² + kTrim3 d³. It holds a normal level's
/// loudness as the drive goes up, so the knob changes how dense the sound is, not how loud: fitted (within 0.4 dB) to
/// the RMS of a sawtooth peaking at the unit, which without it came out up to 7.7 dB louder. Signals with more crest
/// (chords) still come out a few dB louder at high drive and sines a few dB quieter, and anything quieter than normal
/// is brought up, which is the compression saturation is
constexpr float kTrim1 = 5.61f;
constexpr float kTrim2 = -7.58f;
constexpr float kTrim3 = 2.89f;

/// What the knob sets: the gain into the curve and the scale out of it, both in q31 sample units
struct Coefficients {
	/// A sample times this is the curve's z (before clamping): the drive's gain over the ceiling, over kC1 so that
	/// small signals come out with the drive's gain, before the trim
	float inGain;
	/// What the curve's ±1 comes out as, in q31 units: the ceiling, trimmed
	float outScale;
	bool operator==(const Coefficients&) const = default;
};

/// For a drive 0 to 1, and the q31 level normal signals peak at for this sound or clip. The ceiling, where the curve
/// flattens, goes from 2 units (so normal levels are nearly clean at the bottom of the knob) to 1, and the trim brings
/// the result back down to a normal level's loudness.
[[nodiscard]] inline Coefficients coefficients(float drive, float unit) {
	const float gain = fast_exp2(kDriveOctaves * drive);
	const float ceiling = unit * fast_exp2(1.f - drive);
	const float trim = fast_exp2(-drive * (kTrim1 + drive * (kTrim2 + drive * kTrim3)));
	return {gain / (kC1 * ceiling), ceiling * trim};
}

/// One sample, with the coefficients (and a voice's amplitude, multiplied into inGain) as they are at it
[[gnu::always_inline]] inline int32_t sample(int32_t input, float inGain, float outScale) {
	const float z = std::clamp(static_cast<float>(input) * inGain, -1.f, 1.f);
	return static_cast<int32_t>(curve(z) * outScale);
}

namespace detail {

/// How the loops here (and bitcrush::process()) are written, for speed on the A9:
///  - Eight samples a pass, as two vectors, A and B, whose steps are written side by side. The NEON unit issues in
///    order and a float step takes several cycles, so one vector's chain of steps mostly waits; GCC won't interleave
///    two chains itself (see Pair in dsp/fixed/osc/analog/core.h).
///  - Few constants held in vectors, so both chains get registers of their own. With too few left, GCC gives the two
///    the same registers and they run one after the other again.
///  - Out of line: inlined into a big caller, they get fewer registers and run slower.

/// process() for a drive that's steady this render. The gain (and a voice's amplitude) goes on in q31: a saturating
/// rounded multiply by a mantissa, then a saturating shift, which clamps to [-1, 1) on the way. The ceiling goes into
/// the curve's coefficients. About 7 cycles a sample on llvm-mca's Cortex-A9 model, mono or stereo
template <bool kAmplitude>
[[gnu::noinline]] inline void runSteady(int32_t* samples, size_t frames, size_t channels, Coefficients c,
                                        float amplitude, float amplitudeStep) {
	const Lanes lanes{channels};

	// Each sample's multiplier (inGain, times the amplitude) is split into a q31 mantissa and a left shift: z in q31
	// is sample * mantissa / 2^31 * 2^shift. The largest multiplier this render sets the shift, so no mantissa
	// reaches 1 (2^31); the amplitude ramps the mantissa.
	const float lastAmplitude = amplitude + amplitudeStep * static_cast<float>(frames);
	const float largestAmplitude =
	    kAmplitude ? std::max(std::abs(amplitude + amplitudeStep), std::abs(lastAmplitude)) : 1.f;
	const float largestMultiplierQ31 = c.inGain * largestAmplitude * 0x1p31f;
	const int32_t shift = std::max(octaveOf(largestMultiplierQ31) + 1, int32_t{0});
	const float mantissaPerAmplitude = c.inGain * exp2i(62 - shift);
	const auto mantissaStep = static_cast<int32_t>(amplitudeStep * lanes.framesPerVector * mantissaPerAmplitude);
	Argon<int32_t> mantissaA =
	    kAmplitude ? (Argon<float>{amplitude}.MultiplyAdd(lanes.frames, amplitudeStep) * mantissaPerAmplitude)
	                     .ConvertTo<int32_t>()
	               : Argon<int32_t>{static_cast<int32_t>(mantissaPerAmplitude)};
	Argon<int32_t> mantissaB = mantissaA + Argon<int32_t>{mantissaStep};
	const Argon<int32_t> mantissaAdvance{mantissaStep * 2};
	const Argon<int32_t> shiftLeft{shift};

	// curve()'s coefficients, times the ceiling
	const Argon<float> c1{kC1 * c.outScale};
	const Argon<float> c3{kC3 * c.outScale};
	const float c5 = kC5 * c.outScale;

	const size_t count = frames * channels;
	const size_t pairEnd = count & ~size_t{7};
	for (size_t i = 0; i < pairEnd; i += 8) {
		Argon<int32_t> qa = Argon<int32_t>::Load(samples + i);
		Argon<int32_t> qb = Argon<int32_t>::Load(samples + i + 4);
		qa = qa.MultiplyRoundFixedQMax(mantissaA);
		qb = qb.MultiplyRoundFixedQMax(mantissaB);
		qa = qa.ShiftLeftSaturate(shiftLeft);
		qb = qb.ShiftLeftSaturate(shiftLeft);
		const Argon<float> a = qa.ConvertTo<float, 31>();
		const Argon<float> b = qb.ConvertTo<float, 31>();
		const Argon<float> a2 = a * a;
		const Argon<float> b2 = b * b;
		Argon<float> pa = c3.MultiplyAdd(a2, c5);
		Argon<float> pb = c3.MultiplyAdd(b2, c5);
		pa = c1.MultiplyAdd(pa, a2);
		pb = c1.MultiplyAdd(pb, b2);
		(a * pa).ConvertTo<int32_t>().StoreTo(samples + i);
		(b * pb).ConvertTo<int32_t>().StoreTo(samples + i + 4);
		if constexpr (kAmplitude) {
			mantissaA = mantissaA + mantissaAdvance;
			mantissaB = mantissaB + mantissaAdvance;
		}
	}

	// What's left (none, for a usual render of 128): a sample at a time
	for (size_t i = pairEnd; i < count; i++) {
		const auto frame = static_cast<float>(i / channels + 1);
		const float inGain = kAmplitude ? c.inGain * (amplitude + amplitudeStep * frame) : c.inGain;
		samples[i] = sample(samples[i], inGain, c.outScale);
	}
}

/// process() while the drive moves: the gain, the ceiling and a voice's amplitude each ramp. Only for the render a
/// knob or automation moves in, so it's left in float, the clamp done by hand
template <bool kAmplitude>
[[gnu::noinline]] inline void runRamping(int32_t* samples, size_t frames, size_t channels, Coefficients from,
                                         Coefficients to, float amplitude, float amplitudeStep) {
	const float perFrame = 1.f / static_cast<float>(frames);
	const float gainStep = (to.inGain - from.inGain) * perFrame;
	const float scaleStep = (to.outScale - from.outScale) * perFrame;

	const Lanes lanes{channels};

	// Each ramp's value in vector A's lanes and B's, and how far both move on a pass
	auto rampA = [&](float start, float step) { return Argon<float>{start}.MultiplyAdd(lanes.frames, step); };
	auto rampB = [&](Argon<float> a, float step) { return a + Argon<float>{step * lanes.framesPerVector}; };
	auto advance = [&](float step) { return Argon<float>{step * 2.f * lanes.framesPerVector}; };

	Argon<float> gainA = rampA(from.inGain, gainStep);
	Argon<float> gainB = rampB(gainA, gainStep);
	const Argon<float> gainAdvance = advance(gainStep);
	Argon<float> levelA = rampA(amplitude, amplitudeStep);
	Argon<float> levelB = rampB(levelA, amplitudeStep);
	const Argon<float> levelAdvance = advance(amplitudeStep);
	Argon<float> scaleA = rampA(from.outScale, scaleStep);
	Argon<float> scaleB = rampB(scaleA, scaleStep);
	const Argon<float> scaleAdvance = advance(scaleStep);

	const size_t count = frames * channels;
	const size_t pairEnd = count & ~size_t{7};
	for (size_t i = 0; i < pairEnd; i += 8) {
		Argon<float> a = Argon<int32_t>::Load(samples + i).ConvertTo<float>() * gainA;
		Argon<float> b = Argon<int32_t>::Load(samples + i + 4).ConvertTo<float>() * gainB;
		if constexpr (kAmplitude) {
			a = a * levelA;
			b = b * levelB;
			levelA = levelA + levelAdvance;
			levelB = levelB + levelAdvance;
		}
		a = a.Max(Argon<float>{-1.f}).Min(Argon<float>{1.f});
		b = b.Max(Argon<float>{-1.f}).Min(Argon<float>{1.f});
		(curve(a) * scaleA).ConvertTo<int32_t>().StoreTo(samples + i);
		(curve(b) * scaleB).ConvertTo<int32_t>().StoreTo(samples + i + 4);
		gainA = gainA + gainAdvance;
		gainB = gainB + gainAdvance;
		scaleA = scaleA + scaleAdvance;
		scaleB = scaleB + scaleAdvance;
	}

	// What's left (none, for a usual render of 128): a sample at a time
	for (size_t i = pairEnd; i < count; i++) {
		const auto frame = static_cast<float>(i / channels + 1);
		float inGain = from.inGain + gainStep * frame;
		if constexpr (kAmplitude) {
			inGain *= amplitude + amplitudeStep * frame;
		}
		samples[i] = sample(samples[i], inGain, from.outScale + scaleStep * frame);
	}
}

} // namespace detail

/// Saturates `frames` frames of `channels` (1 or 2) interleaved samples in place, the coefficients going in a
/// straight line from `from` to `to`, which they reach at the last frame. With kAmplitude, each frame is first
/// scaled by an amplitude starting at `amplitude` + `amplitudeStep` and rising by `amplitudeStep` a frame (1 is
/// unity): a voice's VCA, which comes before the saturation.
template <bool kAmplitude>
inline void process(int32_t* samples, size_t frames, size_t channels, Coefficients from, Coefficients to,
                    float amplitude = 1.f, float amplitudeStep = 0.f) {
	if (frames == 0) [[unlikely]] {
		return;
	}
	if (from == to) [[likely]] {
		detail::runSteady<kAmplitude>(samples, frames, channels, from, amplitude, amplitudeStep);
	}
	else {
		detail::runRamping<kAmplitude>(samples, frames, channels, from, to, amplitude, amplitudeStep);
	}
}

/// The coefficients a sound or clip saturates with, kept from one render to the next so a change of drive ramps
/// across a render instead of stepping
class Ramp {
public:
	/// For this render, from the saturation param's value: whether it's on. If it is, from() and to() are the
	/// coefficients to ramp between (from() being where the last render ended, unless it was off then)
	bool update(int32_t paramValue, float unit) {
		from_ = to_;
		if (paramValue == kOff) {
			wasOn_ = false;
			return false;
		}
		to_ = coefficients(knob(paramValue), unit);
		if (!wasOn_) {
			from_ = to_;
			wasOn_ = true;
		}
		return true;
	}
	[[nodiscard]] Coefficients from() const { return from_; }
	[[nodiscard]] Coefficients to() const { return to_; }

	/// The param's value at the bottom of its knob, where saturation is off
	static constexpr int32_t kOff = std::numeric_limits<int32_t>::min();

private:
	Coefficients from_{};
	Coefficients to_{};
	bool wasOn_ = false;
};

} // namespace saturation

namespace bitcrush {

/// Steps an octave at the bottom of the knob, in bits: 2^4, about 37 dB signal to error, as 8 bit mu-law's (just
/// audible). Finer than that sounds too clean
constexpr float kFinestBits = 4.f;
/// The floor, below which everything is one step, at the bottom of the knob (2^-9 units) and how many octaves it
/// rises over the knob, faster towards the top (to 2^-1 units: a near gate, with 2 or 3 levels left). A note decaying
/// to 20 dB down starts to lose its tail at about 40 of 50
constexpr float kFloorOctaves = -9.f;
constexpr float kFloorRise = 8.f;
/// How far the knob's travel bends: the crush moves along its course 1 + kKnobBend times as fast at the bottom of the
/// knob as an even knob would, and 1 - kKnobBend times as fast at the top. The course itself (the steps an octave and
/// the floor) speeds up towards its end, the floor gating, so this evens that out and then some: each step of the
/// menu crushes about 0.8 dB more at the bottom and 0.45 dB at the top, where there's most to hear
constexpr float kKnobBend = 0.85f;

/// A float's sign, as bits
constexpr uint32_t kSignBit = 0x80000000u;
/// A positive float's bits, read as an integer, are a piecewise linear log2 of it: the exponent, then the significand
/// counting 2^23 to an octave
constexpr float kBitsPerOctave = 0x1p23f;

/// What the knob sets. A magnitude (with the floor added) is quantised as its bits. The process is convert to float,
/// add the floor, then convert the bit pattern to an int and subtract the floor's bit pattern. This value is then
/// rounded to the nearest "delta" grid, floorBits are added to it, and it's then reinterpreted as a float again. This
/// means we quantise (log2(magnitude)*2^23) which roughly results in the same number of steps per octave, but fast and
/// smooth because we don't actually need to work by octave.
struct Settings {
	float floor;        ///< added to each magnitude before quantising, taken off after: the linear region near 0
	uint32_t floorBits; ///< the floor's bits, where the grid starts, so 0 comes out as exactly 0
	int32_t delta;      ///< the grid's spacing, in bits
	float inverseDelta; ///< 1 / delta
};

/// For an amount 0 to 1, and the q31 level normal signals peak at for this sound or clip
[[nodiscard]] inline Settings settings(float amount, float unit) {
	const float along = amount + kKnobBend * amount * (1.f - amount);
	const float floor = unit * fast_exp2(kFloorOctaves + kFloorRise * along * along); // where the lowest step is
	const auto delta =
	    static_cast<int32_t>(kBitsPerOctave * fast_exp2(-kFinestBits * (1.f - along)) + 0.5f); // step size
	return {floor, std::bit_cast<uint32_t>(floor), delta, 1.f / static_cast<float>(delta)};
}

/// Quantises magnitudes m (all at least the floor) and takes the floor back off
[[gnu::always_inline]] inline Argon<float> quantise(Argon<float> m, const Settings& settings) {
	const Argon<uint32_t> floorBits{settings.floorBits};
	const Argon<uint32_t> above = m.As<uint32_t>() - floorBits;
	// Rounded to nearest by converting with one fractional bit and a rounding shift (-ffast-math may fold the usual
	// add-and-subtract trick away)
	const Argon<uint32_t> steps =
	    (above.ConvertTo<float>() * settings.inverseDelta).ConvertTo<int32_t, 1>().ShiftRightRound<1>().As<uint32_t>();
	return floorBits.MultiplyAdd(steps, static_cast<uint32_t>(settings.delta)).As<float>() - settings.floor;
}

/// Bitcrushes `count` samples in place (any number, though a multiple of 8 is fastest).
///
/// Written as saturation::detail describes: quantise() on two vectors side by side, holding fewer constants
[[gnu::noinline]] inline void process(int32_t* samples, size_t count, const Settings& settings) {
	const Argon<float> floor{settings.floor};
	const Argon<uint32_t> floorBits{settings.floorBits};
	const float inverseDelta = settings.inverseDelta;
	const auto delta = static_cast<uint32_t>(settings.delta);

	const size_t pairEnd = count & ~size_t{7};
	for (size_t i = 0; i < pairEnd; i += 8) {
		const Argon<float> xa = Argon<int32_t>::Load(samples + i).ConvertTo<float>();
		const Argon<float> xb = Argon<int32_t>::Load(samples + i + 4).ConvertTo<float>();
		const Argon<float> absA = xa.Absolute();
		const Argon<float> absB = xb.Absolute();
		const Argon<uint32_t> signA = xa.As<uint32_t>() ^ absA.As<uint32_t>();
		const Argon<uint32_t> signB = xb.As<uint32_t>() ^ absB.As<uint32_t>();
		const Argon<uint32_t> aboveA = (absA + floor).As<uint32_t>() - floorBits;
		const Argon<uint32_t> aboveB = (absB + floor).As<uint32_t>() - floorBits;
		const Argon<float> scaledA = aboveA.ConvertTo<float>() * inverseDelta;
		const Argon<float> scaledB = aboveB.ConvertTo<float>() * inverseDelta;
		const Argon<uint32_t> stepsA = scaledA.ConvertTo<int32_t, 1>().ShiftRightRound<1>().As<uint32_t>();
		const Argon<uint32_t> stepsB = scaledB.ConvertTo<int32_t, 1>().ShiftRightRound<1>().As<uint32_t>();
		const Argon<float> ma = floorBits.MultiplyAdd(stepsA, delta).As<float>() - floor;
		const Argon<float> mb = floorBits.MultiplyAdd(stepsB, delta).As<float>() - floor;
		(ma.As<uint32_t>() | signA).As<float>().ConvertTo<int32_t>().StoreTo(samples + i);
		(mb.As<uint32_t>() | signB).As<float>().ConvertTo<int32_t>().StoreTo(samples + i + 4);
	}

	// What's left (none, for a usual render): through quantise() a sample at a time
	const Argon<uint32_t> signBit{kSignBit};
	for (size_t i = pairEnd; i < count; i++) {
		const Argon<float> x{static_cast<float>(samples[i])};
		const Argon<float> magnitude = quantise(x.Absolute() + floor, settings);
		samples[i] =
		    (magnitude.As<uint32_t>() | (x.As<uint32_t>() & signBit)).As<float>().ConvertTo<int32_t>().GetLane<0>();
	}
}

} // namespace bitcrush

namespace decimation {

/// How far the rate goes down over the knob, in octaves: 256x, to 172 Hz
constexpr float kOctaves = 8.f;

/// The hold's phase increment a sample, a 32 bit phase wrapping once each held sample, for an amount 0 to 1
[[nodiscard]] inline uint32_t increment(float amount) {
	constexpr float kLargest = 4294967040.f; // the largest float below 2^32, so the conversion can't overflow
	return static_cast<uint32_t>(std::min(fast_exp2(-kOctaves * amount) * 0x1p32f, kLargest));
}

/// The hold's state, kept from one render to the next
struct State {
	uint32_t phase;
	int32_t heldL;
	int32_t heldR;
};

/// Sample and hold on `frames` frames in place, interleaved stereo or (kStereo false) mono: a new sample taken each
/// time the phase wraps. Mono holds the same in both channels' state, as two equal channels would
template <bool kStereo = true>
inline void process(int32_t* lr, size_t frames, uint32_t increment, State& state) {
	uint32_t phase = state.phase;
	int32_t heldL = state.heldL;
	int32_t heldR = state.heldR;
	constexpr size_t kChannels = kStereo ? 2 : 1;
	int32_t* const end = lr + frames * kChannels;
	for (int32_t* p = lr; p != end; p += kChannels) {
		const uint32_t next = phase + increment;
		if (next < phase) { // wrapped
			heldL = p[0];
			if constexpr (kStereo) {
				heldR = p[1];
			}
		}
		phase = next;
		p[0] = heldL;
		if constexpr (kStereo) {
			p[1] = heldR;
		}
	}
	state = {phase, heldL, kStereo ? heldR : heldL};
}

} // namespace decimation

} // namespace deluge::dsp::smooth
