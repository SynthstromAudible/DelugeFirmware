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
#include <bit>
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

// The 6581's: reSIDfp's (libresidfp 17c9c06, 2026-12-09, its default filter settings), measured every 16 steps of FC
// and either side of every 128th: the lowest frequency its lowpass is 3 dB down at, res 0, a quiet input. Read along
// straight lines between them (straight()). About 290 Hz to FC 352, then rising to 23 kHz, a sawtooth: at every 128th
// step, where the 6581's cutoff DAC carries into a higher bit, it falls back, the most half way (11.3 kHz to 10.1 kHz)
// and at 512 (2.5 to 1.9 kHz). reSIDfp's 6581 is heavily damped down low, its corner (where it's 90° out) up to 1.3 kHz
// while it's 3 dB down by 290 Hz: this filter keeps Q 0.707 at res 0, so it follows the −3 dB point, how bright it
// sounds. Between FC 352 and 432, reSIDfp's response wanders near −3 dB before it falls, so there it's rougher.
// (Before, these were reSID 0.16's points, from one measured chip, smooth but for one drop half way: 220 Hz across the
// bottom quarter, 420 Hz at FC 512, 6 kHz dropping to 4.6 kHz half way, 18 kHz at the top.)
constexpr std::array<CurvePoint, 144> k6581Points{{
    {0, 290},      {16, 290},     {32, 290},     {48, 290},     {64, 290},     {80, 290},     {96, 290},
    {112, 290},    {127, 290},    {128, 290},    {144, 290},    {160, 290},    {176, 290},    {192, 290},
    {208, 290},    {224, 290},    {240, 290},    {255, 290},    {256, 290},    {272, 290},    {288, 290},
    {304, 290},    {320, 290},    {336, 290},    {352, 290},    {368, 705},    {383, 750},    {384, 428},
    {400, 769},    {416, 860},    {432, 1245},   {448, 1359},   {464, 1690},   {480, 1875},   {496, 2167},
    {511, 2452},   {512, 1904},   {528, 2225},   {544, 2507},   {560, 2682},   {576, 2994},   {592, 3352},
    {608, 3587},   {624, 3833},   {639, 4133},   {640, 4058},   {656, 4374},   {672, 4679},   {688, 5069},
    {704, 5279},   {720, 5629},   {736, 5947},   {752, 6294},   {767, 6716},   {768, 6346},   {784, 6730},
    {800, 7024},   {816, 7366},   {832, 7650},   {848, 7974},   {864, 8275},   {880, 8603},   {895, 8996},
    {896, 8799},   {912, 9140},   {928, 9447},   {944, 9811},   {960, 9998},   {976, 10350},  {992, 10624},
    {1008, 10953}, {1023, 11295}, {1024, 10147}, {1040, 10528}, {1056, 10820}, {1072, 11109}, {1088, 11383},
    {1104, 11701}, {1120, 11951}, {1136, 12246}, {1151, 12553}, {1152, 12420}, {1168, 12729}, {1184, 12992},
    {1200, 13301}, {1216, 13508}, {1232, 13810}, {1248, 14070}, {1264, 14361}, {1279, 14628}, {1280, 14367},
    {1296, 14675}, {1312, 14911}, {1328, 15157}, {1344, 15386}, {1360, 15658}, {1376, 15877}, {1392, 16140},
    {1407, 16432}, {1408, 16306}, {1424, 16545}, {1440, 16757}, {1456, 16995}, {1472, 17253}, {1488, 17474},
    {1504, 17702}, {1520, 17917}, {1535, 18188}, {1536, 17747}, {1552, 18011}, {1568, 18192}, {1584, 18430},
    {1600, 18620}, {1616, 18850}, {1632, 19022}, {1648, 19275}, {1663, 19491}, {1664, 19394}, {1680, 19598},
    {1696, 19804}, {1712, 20013}, {1728, 20200}, {1744, 20376}, {1760, 20572}, {1776, 20741}, {1791, 20935},
    {1792, 20817}, {1808, 21002}, {1824, 21156}, {1840, 21369}, {1856, 21476}, {1872, 21702}, {1888, 21875},
    {1904, 22061}, {1919, 22242}, {1920, 22131}, {1936, 22354}, {1952, 22497}, {1968, 22625}, {1984, 22770},
    {2000, 22952}, {2016, 23098}, {2032, 23209}, {2047, 23400},
}};
constexpr std::array<CurvePoint, 19> k8580Points{{
    {0, 0},        {0, 0},        {128, 800},    {256, 1600},   {384, 2500},   {512, 3300},  {640, 4100},
    {768, 4800},   {896, 5600},   {1024, 6500},  {1152, 7500},  {1280, 8400},  {1408, 9200}, {1536, 9800},
    {1664, 10500}, {1792, 11000}, {1920, 11700}, {2047, 12500}, {2047, 12500},
}};

/// The curve through @p points at @p x, straight between each two: rising, or where two points sit one step apart,
/// falling back, as the 6581's does
float straight(std::span<const CurvePoint> points, float x) {
	x = std::clamp(x, static_cast<float>(points.front().fc), static_cast<float>(points.back().fc));
	const auto after = std::upper_bound(points.begin(), points.end(), x,
	                                    [](float value, const CurvePoint& point) { return value < point.fc; });
	if (after == points.end()) {
		return static_cast<float>(points.back().hz);
	}
	const CurvePoint& b = *after;
	const CurvePoint& a = *(after - 1);
	const float t = (x - static_cast<float>(a.fc)) / static_cast<float>(b.fc - a.fc);
	return static_cast<float>(a.hz) + (t * static_cast<float>(b.hz - a.hz));
}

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

/// log2 of the LPF frequency param's final value at the knob's middle (25): its neutral value, 2,000,000, through
/// getExp(), is 4,000,000
constexpr float kLog2MiddleFrequency = 21.931568569324174f;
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

/// log2(@p x) for x > 0, to within 3e-6 (an octave's): the float's exponent, plus its mantissa's log2 by a polynomial.
/// Cheaper than the library's: configure() runs for every voice every block
float fastLog2(float x) {
	const auto bits = std::bit_cast<uint32_t>(x);
	const auto exponent = static_cast<float>(static_cast<int32_t>(bits >> 23) - 127);
	const float m = std::bit_cast<float>((bits & 0x007FFFFFu) | 0x3F800000u) - 1.f; // 0 to 1
	// log2(1 + m) on 0 to 1, by Horner's rule
	float p = -0.0258411f;
	p = (p * m) + 0.1217970f;
	p = (p * m) - 0.2779042f;
	p = (p * m) + 0.4575485f;
	p = (p * m) - 0.7181452f;
	p = (p * m) + 1.4425449f;
	return exponent + (p * m);
}

/// tan(@p x) for 0 <= x <= 0.45π, to within 3e-5 of it: its [5/4] Padé approximant, for the same reason
float fastTan(float x) {
	const float x2 = x * x;
	return x * (945.f + x2 * (-105.f + x2)) / (945.f + x2 * (-420.f + 15.f * x2));
}

} // namespace

float SidFilter::cutoffRegister(q31_t frequency) {
	if (frequency <= 0) {
		return 0.f;
	}
	const float octaves = fastLog2(static_cast<float>(frequency)) - kLog2MiddleFrequency;
	return std::clamp(((octaves / kKnobOctaves) + 0.5f) * 2047.f, 0.f, 2047.f);
}

/// interpolate() on the 8580's points, which sit every 128 FC (its ends repeated): the stretch found directly
float interpolate8580(float x) {
	x = std::clamp(x, 0.f, 2047.f);
	const auto i = std::min<size_t>(static_cast<size_t>(x * (1.f / 128.f)), 15);
	return interpolate(std::span<const CurvePoint>{k8580Points}.subspan(i, 4), x);
}

float SidFilter::cutoffHz(Chip chip, float fc) {
	return chip == Chip::MOS8580 ? interpolate8580(fc) : straight(k6581Points, fc);
}

SidFilter::Resistor SidFilter::resistorAt(float hz, float g) {
	const float v = kV / std::sqrt(std::sqrt(std::max(hz, 1.f) / 1000.f));
	return {.gHalfInverseV = 0.5f * g / v, .inverseLimit = 1.f / (kSoft * v)};
}

float SidFilter::resonanceQ(Chip chip, float amount) {
	amount = std::clamp(amount, 0.f, 1.f);
	if (chip == Chip::MOS8580) {
		return std::exp2(((15.f * amount) - 4.f) / 8.f);
	}
	return 0.707f + amount;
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
	const float g = fastTan(std::numbers::pi_v<float> * std::min(hz, 0.45f * kSampleRate) / kSampleRate);
	// The resonance param runs 0 to about 2^29 (as SVFilter takes it): the chip's res 0 to 15
	const float damping = 1.f / resonanceQ(chip, static_cast<float>(resonance) * 0x1p-29f);
	const Mix mix = mixAt(static_cast<float>(lpfMorph) * 0x1p-31f);
	const bool distorts = chip == Chip::MOS6581;
	if (distorts != distorts_) {
		// The 6581 keeps its states kDrive times the 8580's: switching between them carries on at the same level
		const float rescale = distorts ? kDrive : 1.f / kDrive;
		for (State* state : {&l, &r}) {
			state->s1 *= rescale;
			state->s2 *= rescale;
			state->dcIn = 0.f;
			state->dcOut = 0.f;
		}
		distorts_ = distorts;
	}
	// The 6581 runs at kDrive times the level, to saturate at the chip's levels: its outputs come back down here
	const float outputGain = distorts_ ? kOutputGain / kDrive : kOutputGain;
	// The chip's outputs: its lowpass and highpass come out inverted, its bandpass not (reSID: Vhp = Vbp / Q − Vlp −
	// Vi, with Vbp' = −w0 · Vhp and Vlp' = −w0 · Vbp). All taken inverted again here, so the lowpass isn't
	const float scale = 1.f / (1.f + (damping * g) + (g * g));
	c_ = {.g = g,
	      .scale = scale,
	      .dampingScale = (damping + g) * scale,
	      .low = mix.low * outputGain,
	      .band = -mix.band * outputGain,
	      .high = mix.high * outputGain,
	      .resistor = distorts ? resistorAt(hz, g) : Resistor{}};
	return filterGain;
}

template <bool kDistorts>
[[gnu::always_inline]] inline float SidFilter::step(float input, State& state, const Coeffs& c) {
	if constexpr (kDistorts) {
		input = inputStage(input);
	}
	// The highpass as the linear filter solves it, (input − (1 / Q + g) · s1 − s2) · scale, multiplied out so the
	// states' two products are worked out side by side; then on the 6581 each integrator's input through its
	// resistor. Bending the inputs, not the states, distorts without making the integrators leak
	const float high = (input * c.scale) - (c.dampingScale * state.s1) - (c.scale * state.s2);
	const float v1 = kDistorts ? gainedResistor(high, c.g, c.resistor) : c.g * high;
	const float band = v1 + state.s1;
	state.s1 = band + v1;
	const float v2 = kDistorts ? gainedResistor(band, c.g, c.resistor) : c.g * band;
	const float low = v2 + state.s2;
	state.s2 = low + v2;
	const float output = (c.low * low) + (c.band * band) + (c.high * high);
	if constexpr (kDistorts) {
		state.dcOut = output - state.dcIn + (kDcPole * state.dcOut);
		state.dcIn = output;
		return state.dcOut;
	}
	return output;
}

template <bool kDistorts>
void SidFilter::filterMonoAs(q31_t* startSample, q31_t* endSample, int32_t sampleIncrement) {
	// Locals, so stores through the sample pointer can't make the compiler reload them every sample
	const Coeffs c = c_;
	State s = l;
	for (q31_t* sample = startSample; sample < endSample; sample += sampleIncrement) {
		*sample = q31_from_float(step<kDistorts>(q31_to_float(*sample), s, c));
	}
	l = s;
}

template <bool kDistorts>
void SidFilter::filterStereoAs(q31_t* startSample, q31_t* endSample) {
	const Coeffs c = c_;
	State sl = l;
	State sr = r;
	for (q31_t* sample = startSample; sample < endSample; sample += 2) {
		sample[0] = q31_from_float(step<kDistorts>(q31_to_float(sample[0]), sl, c));
		sample[1] = q31_from_float(step<kDistorts>(q31_to_float(sample[1]), sr, c));
	}
	l = sl;
	r = sr;
}

[[gnu::hot]] void SidFilter::doFilter(q31_t* startSample, q31_t* endSample, int32_t sampleIncrement) {
	if (distorts_) {
		filterMonoAs<true>(startSample, endSample, sampleIncrement);
	}
	else {
		filterMonoAs<false>(startSample, endSample, sampleIncrement);
	}
}

[[gnu::hot]] void SidFilter::doFilterStereo(q31_t* startSample, q31_t* endSample) {
	if (distorts_) {
		filterStereoAs<true>(startSample, endSample);
	}
	else {
		filterStereoAs<false>(startSample, endSample);
	}
}

} // namespace deluge::dsp::filter
