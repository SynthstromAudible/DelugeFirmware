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

#include "dsp/float/physical/layered_drum_voicing.h"

#include "dsp/core/sample.h"
#include "dsp/float/envelope/envelope.h"
#include "dsp/float/filter/chamberlin_svf.h"
#include "dsp/float/math/clamp.h"
#include "dsp/float/math/detail.h"
#include "dsp/float/math/sine.h"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace deluge::dsp::fp::voicing {

namespace {

#pragma clang fp contract(off) reassociate(off) reciprocal(off)

/// The rate the resonator's constants are given at.
constexpr double kLayeredDrumRate = 48000.0;
/// ln 0.767327011: the tube's driven-end pole at 48 kHz.
constexpr double kLnDrivePole = -0.2648422177594433;
/// The far end's gain scale, 4.15679824e-10·48000².
constexpr double kFarGainScale = 0.957726314496;
/// The speed of sound in the bore, m/s.
constexpr double kSpeedOfSound = 343.0;

/// e^{-x} for x >= 0, library-free.
[[nodiscard]] double exp_neg(double x) {
	return ::deluge::dsp::fp::detail::exp_negative(x);
}

/// What both resonators share: λ, D and B.
struct Common {
	double loss;   ///< λ.
	double period; ///< D in samples at fs.
	double t;      ///< 1 − t′, the TUNE position.
	double body;   ///< B.
	double scale;  ///< fs/48000.
};

[[nodiscard]] Common common(f32 decay, f32 body, f32 tune, f32 fs) {
	const double d = clamp_nan_low(static_cast<double>(decay), 0.0, 1.0);
	const double t_prime =
	    clamp_nan_low(((clamp_nan_low(static_cast<double>(tune), 0.0, 1.0) * 255.0) - 24.0) / 231.0, 0.0, 1.0);
	const double scale = clamp_nan_low(static_cast<double>(fs), 1000.0, 1e6) / kLayeredDrumRate;
	return {.loss = static_cast<double>(layered_drum_curve(static_cast<f32>(1.0 - (d * d)))),
	        .period = (24.0 + (2376.0 * (1.0 - t_prime))) * scale,
	        .t = 1.0 - t_prime,
	        .body = clamp_nan_low(static_cast<double>(body), 0.0, 1.0),
	        .scale = scale};
}

/// The least line, in samples, that holds @p samples at 48 kHz at the given scale, with the kernels' guard.
[[nodiscard]] f32 line_for(double samples, double scale) {
	return static_cast<f32>(std::ceil(samples * scale) + 8.0);
}

} // namespace

f32 layered_drum_curve(f32 x) {
	const double v = clamp_nan_low(static_cast<double>(x), 0.0, 1.0);
	// (e^{8x} − 1)/(e^8 − 1) = (e^{−8(1−x)} − e^{−8})/(1 − e^{−8}): exactly 0 at 0 and 1 at 1.
	const double floor = exp_neg(8.0);
	return static_cast<f32>((exp_neg(8.0 * (1.0 - v)) - floor) / (1.0 - floor));
}

LayeredDrumResonatorVoicing layered_drum_string_voicing(f32 decay, f32 body, f32 tune, f32 fs) {
	const Common k = common(decay, body, tune, fs);
	const double comb = (0.2 + (0.8 * clamp_nan_low(k.body - (k.t / 2.0), 0.0, 1.0))) * 192.0 * k.scale;
	LayeredDrumResonatorVoicing v;
	v.comb = {.delay = static_cast<f32>(comb),
	          .feedback = static_cast<f32>(0.4 + (0.45 * k.body)),
	          .glide_samples = static_cast<f32>(480.0 * k.scale),
	          .line_length = line_for(192.0, k.scale)};
	v.comb_input_gain = 0.707945764f;
	v.loop_feed_gain = 1.2f;
	v.string = {.frequency = static_cast<f32>(1.0 / k.period),
	            .loop_gain = static_cast<f32>(0.998 * (1.0 - k.loss)),
	            .tap_gain = static_cast<f32>(-(0.25 + (0.5 * k.body))),
	            .period_glide_samples = static_cast<f32>(7680.0 * k.scale),
	            .gain_glide_samples = static_cast<f32>(480.0 * k.scale),
	            .line_length = line_for(2400.0, k.scale)};
	v.diffuse = 0.4f;
	v.direct = 1.f;
	return v;
}

LayeredDrumResonatorVoicing layered_drum_tube_voicing(f32 decay, f32 body, f32 tune, f32 fs) {
	const Common k = common(decay, body, tune, fs);
	const double rate = k.scale * kLayeredDrumRate;
	const double r = 0.001 + (0.02 * (1.0 - k.body));
	const double omega = kSpeedOfSound * ((2.1393 / (0.01 + (0.49 * (1.0 - k.body)))) - 0.5);
	const double wt = omega / rate;
	const double p = exp_neg(wt);
	LayeredDrumResonatorVoicing v;
	v.tube = {.period = static_cast<f32>(k.period),
	          .reflection = static_cast<f32>(1.0 - k.loss),
	          .drive_pole = static_cast<f32>(exp_neg(-kLnDrivePole / k.scale)),
	          .junction_pole = static_cast<f32>(exp_neg((1.0 - r) * kSpeedOfSound / (2.0 * r) / rate)),
	          .far_pole = static_cast<f32>(p),
	          .far_gain = static_cast<f32>(-kFarGainScale * wt * wt * p),
	          .glide_samples = static_cast<f32>(7680.0 * k.scale),
	          .line_length = line_for(1200.0, k.scale)};
	v.diffuse = static_cast<f32>(0.5 + (0.412537575 * k.body));
	v.direct = static_cast<f32>(1.0 - (0.292054236 * k.body));
	return v;
}

namespace {

/// The rate the layer's constants are given at.
constexpr double kVoiceRate = 24000.0;
/// 2^31, the phase span for an attack, a release or the sweep.
constexpr double kSpan = 2147483648.0;
/// −e⁻⁸/(1 − e⁻⁸): where the dB-linear fall c(1 − t/T) aims as an exponential.
[[nodiscard]] double fall_aim() {
	const double floor = exp_neg(8.0);
	return -floor / (1.0 - floor);
}

/// The layered drum's curve in double.
[[nodiscard]] double curve(double x) {
	return static_cast<double>(layered_drum_curve(static_cast<f32>(x)));
}

/// @p ticks at 24 kHz in samples at @p fs.
[[nodiscard]] double samples(double ticks, f32 fs) {
	return ticks * clamp_nan_low(static_cast<double>(fs), 1000.0, 1e6) / kVoiceRate;
}

/// atan(@p x) for x >= 0, library-free: halved twice by atan(x) = 2·atan(x/(1 + √(1 + x²))), then its series.
[[nodiscard]] double arctan(double x) {
	double scale = 1.0;
	for (int i = 0; i < 3; ++i) {
		x = x / (1.0 + std::sqrt(1.0 + (x * x)));
		scale = scale * 2.0;
	}
	double sum = 0.0;
	double power = x;
	const double x2 = x * x;
	for (int n = 0; n < 24; ++n) {
		sum = sum + (((n % 2 == 0) ? power : -power) / static_cast<double>((2 * n) + 1));
		power = power * x2;
	}
	return scale * sum;
}

/// ln(@p x) for x > 0, library-free: square roots take x within 1 % of 1 (k of them scale the result by 2^k), then
/// the series of ln(1 + u).
[[nodiscard]] double log_positive(double x) {
	int k = 0;
	while (x > 1.01 || x < 0.99) {
		x = std::sqrt(x);
		++k;
	}
	const double u = x - 1.0;
	double sum = 0.0;
	double power = u;
	for (int n = 1; n <= 30; ++n) {
		sum = sum + (((n % 2 == 1) ? power : -power) / static_cast<double>(n));
		power = power * u;
	}
	return sum * static_cast<double>(1 << k);
}

/// The fp::OnePole cutoff whose pole is @p pole_24k at 24 kHz, at @p fs: the pole carried through seconds, then
/// g = (1 − p)/(1 + p) = tan(π·fc).
[[nodiscard]] f32 one_pole_cutoff(double pole_24k, f32 fs) {
	// p^(24000/fs) = e^{ln(p)·24000/fs}; ln(p) < 0.
	const double ln_pole = -[](double p) {
		// −ln p for p in (0, 1), library-free: halve toward 1 by square roots, then the series of ln(1 − u).
		int k = 0;
		while (p < 0.99) {
			p = std::sqrt(p);
			++k;
		}
		const double u = 1.0 - p;
		double sum = 0.0;
		double power = u;
		for (int n = 1; n <= 30; ++n) {
			sum = sum + (power / static_cast<double>(n));
			power = power * u;
		}
		return sum * static_cast<double>(1 << k);
	}(pole_24k);
	const double scale = kVoiceRate / clamp_nan_low(static_cast<double>(fs), 1000.0, 1e6);
	const double p = exp_neg(-ln_pole * scale);
	return static_cast<f32>(arctan((1.0 - p) / (1.0 + p)) / std::numbers::pi);
}

/// A segment from @p from to @p target in @p length samples along the exponential whose asymptote is @p aim: the
/// envelope's curve of k = log2((from − aim)/(target − aim)) octaves, whose asymptote is target − (from − target)/(2^k
/// − 1).
[[nodiscard]] Segment<f32> arc(double from, double target, double aim, double length, f32 next) {
	const double octaves = std::log2((from - aim) / (target - aim));
	return ::deluge::dsp::fp::detail::segment(static_cast<f32>(target), static_cast<f32>(length),
	                                          static_cast<f32>(octaves), next);
}

/// The one-pole fall of time constant @p tau samples from @p from toward @p aim, ending at @p target: an @ref arc as
/// long as the one-pole takes, τ·ln((from − aim)/(target − aim)).
[[nodiscard]] Segment<f32> fall(double from, double target, double aim, double tau, f32 next) {
	return arc(from, target, aim, tau * std::log((from - aim) / (target - aim)), next);
}

} // namespace

f32 layered_drum_pitch_hz(f32 pitch) {
	const double p = clamp_nan_low(static_cast<double>(pitch), 0.0, 1.0);
	return static_cast<f32>(20.0 + (4480.0 * p * p));
}

f32 layered_drum_depth(f32 mod_amount_signed, f32 fs) {
	const double a = clamp_nan_low(static_cast<double>(mod_amount_signed), -1.27, 1.27);
	return static_cast<f32>(a * a * a * 12000.0 / clamp_nan_low(static_cast<double>(fs), 1000.0, 1e6));
}

Envelope::Settings layered_drum_sweep(f32 mod_rate, f32 fs) {
	const double ticks = kSpan / ((curve(static_cast<double>(mod_rate)) * 67086496.0) + 22369.0);
	Program p;
	p.segments[0] = fall(1.0, 0.0, fall_aim(), samples(ticks, fs) / 8.0, kOff);
	p.restart = 1.F;
	return {.program = p};
}

f32 layered_drum_sweep_smoothing(f32 fs) {
	// NOLINTNEXTLINE(modernize-use-std-numbers): the sweep pole, not log10(e).
	constexpr double kSweepPole = 0.434598207;
	return one_pole_cutoff(kSweepPole, fs);
}

f32 layered_drum_mod_sine_hz(f32 mod_rate) {
	return static_cast<f32>(((curve(static_cast<double>(mod_rate)) * 268430976.0) + 4474.0) * kVoiceRate
	                        / 4294967296.0);
}

f32 layered_drum_random_rate(f32 mod_rate, f32 fs) {
	return static_cast<f32>(static_cast<double>(layered_drum_mod_sine_hz(mod_rate))
	                        / clamp_nan_low(static_cast<double>(fs), 1000.0, 1e6));
}

Envelope::Settings layered_drum_amp_eg(LayeredDrumEg eg, f32 attack, f32 release, f32 velocity, f32 fs) {
	const double a = 1.0 - clamp_nan_low(static_cast<double>(attack), 0.0, 1.0);
	const double r = 1.0 - clamp_nan_low(static_cast<double>(release), 0.0, 1.0);
	const double v = clamp_nan_low(static_cast<double>(velocity), 0.0, 1.0) * 31.0;
	const double attack_samples = samples(kSpan / ((curve(a * a) * 268345984.0) + 89478.0), fs);
	const double release_samples = samples(kSpan / (((curve(r * r) * 67086496.0) + 22369.0) * (1.0 - (v / 64.0))), fs);
	const double floor = exp_neg(8.0);
	Program p;
	switch (eg) {
	case LayeredDrumEg::AD:
		// 1 − c(1 − x): rising toward 1/(1 − e⁻⁸) with time constant T/8, landing on 1 at T.
		p.segments[0] = fall(0.0, 1.0, 1.0 / (1.0 - floor), attack_samples / 8.0, 1.F);
		p.segments[1] = fall(1.0, 0.0, fall_aim(), release_samples / 8.0, kOff);
		p.restart = 0.F;
		break;
	case LayeredDrumEg::EXP: {
		// c(x): growing away from −1/(e⁸ − 1) by e^{8/T} a sample, landing on 1 at T: a curve of −8/ln 2 octaves.
		p.segments[0] = arc(0.0, 1.0, -floor / (1.0 - floor), std::max(attack_samples, 1.0), 1.F);
		p.segments[1] = fall(1.0, 0.0, fall_aim(), release_samples / 8.0, kOff);
		p.restart = 0.F;
		break;
	}
	case LayeredDrumEg::MULTI_PEAK: {
		// c(0.9 + 0.1·frac(1.8(1 − x))): c falls along y at 0.18/T a sample, so with time constant T/1.44, from
		// c(0.98) to c(0.9), jumps to c(1) = 1, falls to c(0.9) again, jumps to 1, and the release begins.
		const double tau = attack_samples / 1.44;
		const double high = curve(0.98);
		const double low = curve(0.9);
		p.segments[0] = fall(high, low, fall_aim(), tau, 1.F);
		p.segments[1] = ::deluge::dsp::fp::detail::segment(1.F, 1.F, 0.F, 2.F);
		p.segments[2] = fall(1.0, low, fall_aim(), tau, 3.F);
		p.segments[3] = ::deluge::dsp::fp::detail::segment(1.F, 1.F, 0.F, 4.F);
		p.segments[4] = fall(1.0, 0.0, fall_aim(), release_samples / 8.0, kOff);
		p.restart = static_cast<f32>(high);
		break;
	}
	}
	return {.program = p};
}

f32 layered_drum_amp_smoothing(f32 fs) {
	return one_pole_cutoff(0.949249744, fs);
}

f32 layered_drum_level(f32 level, f32 velocity) {
	const double l = clamp_nan_low(static_cast<double>(level), 0.0, 1.0) * 255.0 / 520.4;
	return static_cast<f32>(l * (1.0 + (0.05 * 31.0 * clamp_nan_low(static_cast<double>(velocity), 0.0, 1.0))));
}

ChamberlinSvf::Settings layered_drum_noise_filter(int source, f32 fs) {
	const double rate = clamp_nan_low(static_cast<double>(fs), 1000.0, 1e6);
	// f = 2·sin(π·fc/fs) at the map's corners: sin(π·u) = sine_unit(u/2).
	const auto coefficient = [&](double hz) {
		return 2.0 * static_cast<double>(sine_unit(static_cast<f32>(std::min(hz / rate, 0.49) / 2.0)));
	};
	// The map's corners at 24 kHz: f(0) = 0.005236 is 20 Hz, f(1) = 1.17557 is 4.8 kHz.
	const double low = coefficient(20.0);
	const double high = coefficient(4800.0);
	ChamberlinSvf::Settings s{
	    .damping = 0.5F, .coefficient_scale = static_cast<f32>(high - low), .coefficient_floor = static_cast<f32>(low)};
	switch (source) {
	case 2:
		s.gain_at_0 = 0.473F;
		s.gain_at_1 = 0.265F;
		s.mode = ChamberlinSvf::Mode::HIGH;
		break;
	case 4:
		s.gain_at_0 = 0.490F;
		s.gain_at_1 = 0.343F;
		s.mode = ChamberlinSvf::Mode::BAND;
		break;
	default:
		s.gain_at_0 = 0.487F;
		s.gain_at_1 = 0.414F;
		s.mode = ChamberlinSvf::Mode::LOW;
		break;
	}
	return s;
}

f32 layered_drum_fold(f32 fold) {
	return static_cast<f32>(clamp_nan_low(static_cast<double>(fold), 0.0, 1.0) * 0.5);
}

f32 layered_drum_bit_levels(f32 bit) {
	constexpr double kMost = 16777215.0;
	const double x = clamp_nan_low(static_cast<double>(bit), 0.0, 1.0);
	if (x <= 0.0) {
		return static_cast<f32>(kMost);
	}
	if (x >= 1.0) {
		return 1.F;
	}
	// ⌊6.6·((1 − x)/x)^p⌋, p = 1 + 0.28·(1 − x): 6.6 at the middle.
	const double p = 1.0 + (0.28 * (1.0 - x));
	const double ln_ratio = log_positive((1.0 - x) / x);
	const double power = p * ln_ratio;
	const double n = 6.6 * (power >= 0.0 ? 1.0 / exp_neg(std::min(power, 700.0)) : exp_neg(-power));
	return static_cast<f32>(std::clamp(std::floor(n), 1.0, kMost));
}

f32 layered_drum_drive(f32 drive) {
	return static_cast<f32>(clamp_nan_low(static_cast<double>(drive), 0.0, 1.0));
}

} // namespace deluge::dsp::fp::voicing
