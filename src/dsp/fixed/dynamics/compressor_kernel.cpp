/*
 * Copyright © 2023-2026 Mark Adams, Synthstrom Audible Limited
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

#include "dsp/fixed/dynamics/compressor_kernel.h"

#include "base/sample_rate.h" // base::kSampleRate
#include "dsp/core/fixed_point.h"
#include "dsp/core/stereo_sample.h"
#include "dsp/fixed/shaping/antialiased_tanh.h"

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace deluge::dsp::fixed {

namespace {
/// @brief Q31's full scale as a float: 2^31, the float nearest 2^31 − 1. The mean and the rms are of the samples'
/// words.
constexpr float kFullScaleFloat = 0x1p31F;
} // namespace

float ratio_fraction(Q<31> ratio) {
	return 0.5f + to_float(ratio) / 2;
}

float compressor_attack_ms(Q<31> attack) {
	// The exp runs from 1 to about 7.4, about 2.7 at half the knob.
	return static_cast<float>(0.5 + static_cast<double>((std::exp(2 * to_float(attack)) - 1) * 10));
}

float compressor_release_ms(Q<31> release) {
	// The exp runs from 1 to about 7.4, about 2.7 at half the knob.
	return 50 + (std::exp(2 * to_float(release)) - 1) * 50;
}

float compressor_ratio(Q<31> ratio) {
	return 1 / (1 - ratio_fraction(ratio));
}

float compressor_sidechain_hz(Q<31> sidechain_hpf) {
	// The exp runs from 1 to about 4.5: about 33 Hz at half the knob, 104 Hz at the top.
	return static_cast<float>((std::exp(1.5 * static_cast<double>(to_float(sidechain_hpf))) - 1) * 30);
}

Compressor::Coefficients Compressor::coefficients(const Settings& s) {
	const CompressorKnobs& k = s.knobs;
	const float attack_ms = compressor_attack_ms(k.attack);
	const float release_ms = compressor_release_ms(k.release);
	const float fc = compressor_sidechain_hz(k.sidechain_hpf) / static_cast<float>(base::kSampleRate);
	const float wc = fc / (1 + fc);
	return {
	    .attack_rate = (-1000.0f / base::kSampleRate) / attack_ms,
	    .release_rate = (-1000.0f / base::kSampleRate) / release_ms,
	    .attack_ms = attack_ms,
	    .release_ms = release_ms,
	    .fraction = ratio_fraction(k.ratio),
	    .base_gain = s.base_gain,
	    // The float moveability converted truncating, as the target's cast does
	    .detector_moveability = from_float<31>(wc),
	    // Q<31>::max() is fully wet: the blend is no modulated param, so it needs no headroom.
	    .dry = sub_wrap(Q<31>::max(), k.blend),
	    .wet = k.blend,
	    .mode = k.blend == Q<31>::max() ? Mode::WET : Mode::BLEND,
	};
}

void Compressor::reset(State& s) {
	s.reduction_envelope = 0;
	s.makeup = 0;
	s.mean = 0;
	s.seeded = false;
}

void Compressor::seed(State& s, StereoSample first) {
	AntialiasedTanh::seed(kSaturator, s.loop.saturation_l, first.l);
	AntialiasedTanh::seed(kSaturator, s.loop.saturation_r, first.r);
	s.seeded = true;
}

void Compressor::finish_level(const Coefficients& c, State& s) {
	measure(c, s.loop, s.loop.pending);
	const float last_mean = s.mean;
	const auto ns = static_cast<float>(s.n * 2);
	// The sum is under 2^38, so its two words meet exactly in a double, which rounds once to float as a direct
	// conversion does, without the library call a 64-bit integer conversion makes.
	const auto sum = static_cast<uint64_t>(s.loop.sum);
	const double exact = static_cast<double>(static_cast<uint32_t>(sum >> 32)) * 0x1p32
	                     + static_cast<double>(static_cast<uint32_t>(sum));
	s.mean = (static_cast<float>(exact) / kFullScaleFloat) / ns;
	// A one-pole IIR rather than a long FIR: close, and far cheaper. The more samples in the block, the more weight on
	// its own mean, so the response keeps its speed when the blocks grow under load.
	s.mean = (s.mean * ns + last_mean) / (1 + ns);
	const float rms = kFullScaleFloat * std::sqrt(s.mean);

	// 0 to about 21.5 (full scale); the DAC clips at about 16.
	s.log_rms = std::log(std::max(rms, 1.0f));
}

} // namespace deluge::dsp::fixed
