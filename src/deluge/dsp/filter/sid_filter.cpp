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

#include "dsp/filter/sid_filter.h"
#include "definitions_cxx.hpp"
#include <algorithm>
#include <cmath>
#include <numbers>
#include <span>

namespace deluge::dsp::filter {

namespace {

/// A point on a cutoff curve: FC and the cutoff there, in Hz
struct CurvePoint {
	int16_t fc;
	int16_t hz;
};

// reSID 0.16's points (filter.cc), measured from the chips. A repeated point makes a corner, or with its neighbour
// repeated too, a straight line: the 6581's drop half way, and each curve's ends
constexpr std::array<CurvePoint, 31> k6581Points{{
    {0, 220},      {0, 220},      {128, 230},    {256, 250},    {384, 300},    {512, 420},    {640, 780},
    {768, 1600},   {832, 2300},   {896, 3200},   {960, 4300},   {992, 5000},   {1008, 5400},  {1016, 5700},
    {1023, 6000},  {1023, 6000},  {1024, 4600},  {1024, 4600},  {1032, 4800},  {1056, 5300},  {1088, 6000},
    {1120, 6600},  {1152, 7200},  {1280, 9500},  {1408, 12000}, {1536, 14500}, {1664, 16000}, {1792, 17100},
    {1920, 17700}, {2047, 18000}, {2047, 18000},
}};
constexpr std::array<CurvePoint, 19> k8580Points{{
    {0, 0},        {0, 0},        {128, 800},    {256, 1600},   {384, 2500},   {512, 3300},  {640, 4100},
    {768, 4800},   {896, 5600},   {1024, 6500},  {1152, 7500},  {1280, 8400},  {1408, 9200}, {1536, 9800},
    {1664, 10500}, {1792, 11000}, {1920, 11700}, {2047, 12500}, {2047, 12500},
}};

/// The curve through @p points at @p x, as reSID's interpolate() (spline.h) draws it: each stretch between two points
/// a cubic, its slopes at the ends from the points either side, or where a point's repeated, a second derivative of 0
/// there (or a straight line, both ends repeated)
float interpolate(std::span<const CurvePoint> points, float x) {
	auto px = [&](size_t i) { return static_cast<float>(points[i].fc); };
	auto py = [&](size_t i) { return static_cast<float>(points[i].hz); };
	x = std::clamp(x, px(0), px(points.size() - 1));
	for (size_t i = 0; i + 3 < points.size(); i++) {
		const size_t p0 = i;
		const size_t p1 = i + 1;
		const size_t p2 = i + 2;
		const size_t p3 = i + 3;
		const float x1 = px(p1);
		const float x2 = px(p2);
		if (x1 == x2 || x > x2) {
			continue; // a single point, or not this stretch
		}
		const float dx = x2 - x1;
		const float slope = (py(p2) - py(p1)) / dx;
		float k1;
		float k2;
		if (px(p0) == x1 && x2 == px(p3)) {
			k1 = k2 = slope;
		}
		else if (px(p0) == x1) {
			k2 = (py(p3) - py(p1)) / (px(p3) - x1);
			k1 = (3.f * slope - k2) / 2.f;
		}
		else if (x2 == px(p3)) {
			k1 = (py(p2) - py(p0)) / (x2 - px(p0));
			k2 = (3.f * slope - k1) / 2.f;
		}
		else {
			k1 = (py(p2) - py(p0)) / (x2 - px(p0));
			k2 = (py(p3) - py(p1)) / (px(p3) - x1);
		}
		// The cubic through (x1, y1) and (x2, y2) with those slopes, in Hermite form
		const float t = (x - x1) / dx;
		const float t2 = t * t;
		const float t3 = t2 * t;
		const float y = ((2.f * t3) - (3.f * t2) + 1.f) * py(p1) + (t3 - (2.f * t2) + t) * dx * k1
		                + ((-2.f * t3) + (3.f * t2)) * py(p2) + (t3 - t2) * dx * k2;
		return std::max(y, 0.f);
	}
	return py(points.size() - 1);
}

/// The LPF frequency param's final value at the knob's middle (25): its neutral value, 2,000,000, through getExp()
constexpr float kMiddleFrequency = 4000000.f;
/// The octaves the knob's 0 to 50 spans: its preset value (±2^31) times the param's range (1.4 · 2^29), over 2^32, in
/// 2^26ths (an octave in getExp())
constexpr float kKnobOctaves = 2.f * 0.175f * 32.f;

/// Each output's level at the mixes Morph steps through, in order: LP, LP+BP, BP, BP+HP, HP, HP+LP, all three
constexpr std::array<SidFilter::Mix, 7> kMixes{{
    {1.f, 0.f, 0.f},
    {1.f, 1.f, 0.f},
    {0.f, 1.f, 0.f},
    {0.f, 1.f, 1.f},
    {0.f, 0.f, 1.f},
    {1.f, 0.f, 1.f},
    {1.f, 1.f, 1.f},
}};

/// What the output's multiplied by, as the Deluge's state variable filter (SVFilter) is, so the SID's sits at the same
/// level as the other filters
constexpr float kOutputGain = 1.5f;

} // namespace

float SidFilter::cutoffRegister(q31_t frequency) {
	if (frequency <= 0) {
		return 0.f;
	}
	const float octaves = std::log2(static_cast<float>(frequency) / kMiddleFrequency);
	return std::clamp(((octaves / kKnobOctaves) + 0.5f) * 2047.f, 0.f, 2047.f);
}

float SidFilter::cutoffHz(Chip chip, float fc) {
	return chip == Chip::MOS8580 ? interpolate(k8580Points, fc) : interpolate(k6581Points, fc);
}

SidFilter::Mix SidFilter::mixAt(float morph) {
	const float position = std::clamp(morph, 0.f, 1.f) * static_cast<float>(kMixes.size() - 1);
	const auto from = std::min(static_cast<size_t>(position), kMixes.size() - 2);
	const float t = position - static_cast<float>(from);
	const Mix& a = kMixes[from];
	const Mix& b = kMixes[from + 1];
	return {.low = a.low + ((b.low - a.low) * t),
	        .band = a.band + ((b.band - a.band) * t),
	        .high = a.high + ((b.high - a.high) * t)};
}

q31_t SidFilter::setConfig(q31_t frequency, q31_t resonance, FilterMode lpfMode, q31_t lpfMorph, q31_t filterGain) {
	const Chip chip = lpfMode == FilterMode::SID_8580 ? Chip::MOS8580 : Chip::MOS6581;
	const float hz = cutoffHz(chip, cutoffRegister(frequency));
	// Prewarped, and short of Nyquist (the 6581 reaches 18 kHz, near it at 44.1 kHz)
	const float g = std::tan(std::numbers::pi_v<float> * std::min(hz, 0.45f * kSampleRate) / kSampleRate);
	// The resonance param runs 0 to about 2^29 (as SVFilter takes it): the chip's res 0 to 15
	const float amount = std::clamp(static_cast<float>(resonance) * 0x1p-29f, 0.f, 1.f);
	const float damping = 1.f / (0.707f + amount);
	const Mix mix = mixAt(static_cast<float>(lpfMorph) * 0x1p-31f);
	// The chip's outputs: its lowpass and highpass come out inverted, its bandpass not (reSID: Vhp = Vbp / Q − Vlp −
	// Vi, with Vbp' = −w0 · Vhp and Vlp' = −w0 · Vbp). All taken inverted again here, so the lowpass isn't
	c_ = {.g = g,
	      .damping = damping + g,
	      .scale = 1.f / (1.f + (damping * g) + (g * g)),
	      .low = mix.low * kOutputGain,
	      .band = -mix.band * kOutputGain,
	      .high = mix.high * kOutputGain};
	return filterGain;
}

[[gnu::always_inline]] inline float SidFilter::step(float input, State& state, const Coeffs& c) {
	const float high = (input - (c.damping * state.s1) - state.s2) * c.scale;
	const float v1 = c.g * high;
	const float band = v1 + state.s1;
	state.s1 = band + v1;
	const float v2 = c.g * band;
	const float low = v2 + state.s2;
	state.s2 = low + v2;
	return (c.low * low) + (c.band * band) + (c.high * high);
}

[[gnu::hot]] void SidFilter::doFilter(q31_t* startSample, q31_t* endSample, int32_t sampleIncrement) {
	// Locals, so stores through the sample pointer can't make the compiler reload them every sample
	const Coeffs c = c_;
	State s = l;
	for (q31_t* sample = startSample; sample < endSample; sample += sampleIncrement) {
		*sample = q31_from_float(step(q31_to_float(*sample), s, c));
	}
	l = s;
}

[[gnu::hot]] void SidFilter::doFilterStereo(q31_t* startSample, q31_t* endSample) {
	const Coeffs c = c_;
	State sl = l;
	State sr = r;
	for (q31_t* sample = startSample; sample < endSample; sample += 2) {
		sample[0] = q31_from_float(step(q31_to_float(sample[0]), sl, c));
		sample[1] = q31_from_float(step(q31_to_float(sample[1]), sr, c));
	}
	l = sl;
	r = sr;
}

} // namespace deluge::dsp::filter
