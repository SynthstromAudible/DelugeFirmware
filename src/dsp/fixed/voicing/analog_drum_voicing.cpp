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
 *
 * Heavily based on Mutable Instruments' code, copyright 2013 Emilie Gillet (MIT License):
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy of this software and associated
 * documentation files (the "Software"), to deal in the Software without restriction, including without limitation
 * the rights to use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies of the Software, and to
 * permit persons to whom the Software is furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in all copies or substantial portions of
 * the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO
 * THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 * AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT,
 * TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
 * SOFTWARE.
 */

#include "dsp/fixed/voicing/analog_drum_voicing.h"
#include "dsp/core/fixed_point.h"
#include "dsp/core/sample.h"
#include "dsp/fixed/envelope/strike.h"
#include "dsp/fixed/filter/chamberlin_svf.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <numbers>

namespace deluge::dsp::fixed::analog_drum {

namespace {

/// MI's rate: its sample counts and per-sample ratios are converted at it.
constexpr double kAnalogDrumRate = 48000.0;
/// MI's 16-bit word, in the truncation the kernels take.
constexpr uint8_t kAnalogDrumWord = 12;

/// @brief A level in MI units (32768 is full scale) as Q27; exact below 2^24.
Q<27> level(int32_t mi_units) {
	return from_float_round<27>(static_cast<f32>(mi_units) / 32768.F);
}

/// @brief A pulse of MI's @p mi_units, decaying by d/4096 per sample at 48 kHz, as a Q27 level at @p fs that keeps
/// its area in time: a pulse jumps once per sample and MI's fastest decay within one, so at another rate the same
/// jump would strike a resonator harder or softer (5 % at 44.1 kHz for the snare's). Exactly MI's level at 48 kHz.
Q<27> pulse_level(int32_t mi_units, uint32_t d, f32 fs) {
	const double r48 = static_cast<double>(d) / 4096.0;
	const auto rate = static_cast<double>(fs);
	const double r = std::pow(r48, kAnalogDrumRate / rate);
	const double area_ratio = ((1.0 / (1.0 - r48)) / kAnalogDrumRate) / ((1.0 / (1.0 - r)) / rate);
	return from_float_round<27>(static_cast<f32>(static_cast<double>(mi_units) * area_ratio / 32768.0));
}

/// @brief MI's per-sample decay ratio d/4096 as a time constant.
f32 tau(uint32_t d) {
	return static_cast<f32>(-1.0 / (kAnalogDrumRate * std::log(static_cast<double>(d) / 4096.0)));
}

/// @brief MI's samples at 48 kHz in seconds.
f32 seconds(uint32_t samples) {
	return static_cast<f32>(samples / kAnalogDrumRate);
}

/// @brief MI's pitch word, 1/128 semitone, in Hz.
f32 pitch_hz(int32_t pitch_128) {
	return note_hz(static_cast<f32>(pitch_128) / 128.F);
}

/// @brief MI's resonance word as the r its damping table reads at: entry i of 257 is i/257, at index word ≫ 7.
f32 resonance(int32_t word) {
	return static_cast<f32>(static_cast<double>(word) / (128.0 * 257.0));
}

/// @brief MI's Svf::set_punch on the word its owner hands it, as punch_ / 256.
f32 svf_punch(uint32_t word) {
	return static_cast<f32>((word * word) >> 24U) / 256.F;
}

Strike::Settings strike(uint32_t delay_samples, uint32_t d, f32 fs, Q<27> pedestal = {}) {
	return {.delay_s = seconds(delay_samples),
	        .decay_tau_s = tau(d),
	        .pedestal = pedestal,
	        .truncate_bits = kAnalogDrumWord,
	        .sample_rate = fs};
}

template <int P>
ChamberlinSvf<P>::Settings svf(int32_t pitch_128, int32_t resonance_word, f32 punch, f32 fs, ChamberlinSvfMode mode) {
	return {.cutoff_hz = pitch_hz(pitch_128),
	        .resonance = resonance(resonance_word),
	        .punch = punch,
	        .sample_rate = fs,
	        .mode = mode,
	        .truncate_bits = kAnalogDrumWord};
}

/// MI's lut_env_increments: 257 increments from 8 s down to 0.5 ms at 48 kHz, evenly spaced in increment^(−0.175).
uint32_t env_increment_entry(uint32_t i) {
	constexpr double kExcursion = 4294967296.0;
	constexpr double kGamma = 0.175;
	const double min_increment = kExcursion / (8.0 * kAnalogDrumRate);
	const double max_increment = kExcursion / (0.0005 * kAnalogDrumRate);
	const double lo = std::pow(max_increment, -kGamma);
	const double hi = std::pow(min_increment, -kGamma);
	const double rate = lo + (hi - lo) * static_cast<double>(i) / 256.0;
	return static_cast<uint32_t>(std::pow(rate, -1.0 / kGamma));
}

constexpr std::array<std::array<uint16_t, 4>, 10> kBdMap{{
    {4096, 0, 65535, 32768},
    {8192 + 4096, 0, 65535, 32768},
    {8192, 4096, 49512, 32768},
    {8192, 16384, 40960, 32768},
    {10240, 4096, 24576, 32768},
    {10240, 16384, 24576, 16384},
    {8192, 8192, 32768, 16384},
    {8192, 24576, 49152, 8192},
    {4096, 16384, 40960, 16384},
    {8192, 24576, 49152, 0},
}};

constexpr std::array<std::array<uint16_t, 4>, 10> kSdMap{{
    {24576, 0, 24576, 36864},
    {24576, 0, 16384, 65535},
    {28672, 0, 16384, 36864},
    {28672, 0, 16384, 65535},
    {20488, 0, 32768, 57344},
    {28672, 0, 24576, 65535},
    {20488, 0, 24576, 65535},
    {28672, 0, 32768, 65535},
    {20488, 65535, 16384, 0},
    {65535, 0, 8192, 32768},
}};

/// @brief a + (b − a)·t ≫ 16 in MI's uint16 arithmetic, whose product wraps as the M4's multiply does.
uint16_t lerp16(uint16_t a, uint16_t b, uint16_t t) {
	const auto product = static_cast<int32_t>((static_cast<uint32_t>(b) - a) * t);
	return static_cast<uint16_t>(a + (product >> 16));
}

} // namespace

f32 note_hz(f32 note) {
	return 440.F * std::exp2((note - 69.F) / 12.F);
}

f32 env_time_s(uint16_t decay) {
	const uint32_t a = env_increment_entry(decay >> 8U);
	const uint32_t b = env_increment_entry((decay >> 8U) + 1U);
	const uint32_t increment = a - (((a - b) * (decay & 0xFFU)) >> 8U);
	return static_cast<f32>(4294967296.0 / (static_cast<double>(increment) * kAnalogDrumRate));
}

BassDrumSettings bass_drum(std::array<uint16_t, 4> knobs, bool half_mode, f32 sample_rate) {
	// MI's Configure: frequency, punch, tone, decay; half mode fixes frequency and punch.
	const auto frequency = static_cast<int16_t>(half_mode ? 0 : knobs[0] - 32768);
	const uint16_t punch = half_mode ? 40000 : knobs[1];
	const auto tone = static_cast<uint16_t>(half_mode ? 8192 + (knobs[0] >> 1U) : knobs[2]);
	const uint16_t decay = half_mode ? knobs[1] : knobs[3];

	const int32_t pitch = (31 << 7) + (static_cast<int32_t>(frequency) * 896 >> 15);
	uint32_t scaled = 65535U - decay;
	const uint32_t squared = scaled * scaled >> 16U;
	scaled = squared * scaled >> 18U;
	const auto resonance_word = static_cast<int16_t>(32768 - 128 - static_cast<int32_t>(scaled));
	uint32_t coefficient = tone;
	coefficient = coefficient * coefficient >> 16U;
	const auto tone_coefficient = static_cast<int32_t>(512 + (coefficient >> 2U) * 3);
	const f32 punch_amount = svf_punch((static_cast<uint32_t>(punch) * punch) >> 16U);

	BassDrumSettings s{};
	s.pulse_up = strike(0, 3340, sample_rate);
	s.pulse_down = strike(48, 3072, sample_rate);
	// The pedestal covers pulse_down's wait and its firing sample: one sample more than pulse_down's delay as the
	// kernel rounds it at this rate (the MI original reads pulse_down's done() before stepping it).
	s.pedestal_gate = strike(49, 4093, sample_rate, level(16384));
	const auto rate = static_cast<double>(sample_rate);
	const auto down_samples = static_cast<double>(std::lround(static_cast<double>(s.pulse_down.delay_s) * rate));
	s.pedestal_gate.delay_s = static_cast<f32>((down_samples + 1.0) / rate);
	s.attack_gate = strike(192, 4093, sample_rate);
	s.resonator = svf<1>(pitch, resonance_word, punch_amount, sample_rate, ChamberlinSvfMode::BAND);
	s.resonator_attack = svf<1>(pitch + (17 << 7), resonance_word, punch_amount, sample_rate, ChamberlinSvfMode::BAND);
	s.tone = {.cutoff_hz = static_cast<f32>(tone_coefficient / 32768.0 * kAnalogDrumRate / (2.0 * std::numbers::pi)),
	          .sample_rate = sample_rate,
	          .truncate_bits = kAnalogDrumWord};
	// MI's Trigger takes int32: 12 · 32768 · 0.7 and −19662 · 0.7 truncate.
	s.up_level = pulse_level(static_cast<int32_t>(12 * 32768 * 0.7), 3340, sample_rate);
	s.down_level = pulse_level(static_cast<int32_t>(-19662 * 0.7), 3072, sample_rate);
	s.attack_level = Q<27>{};
	return s;
}

SnareDrumSettings snare_drum(std::array<uint16_t, 4> knobs, bool half_mode, f32 sample_rate) {
	const auto frequency = static_cast<int16_t>(half_mode ? 0 : knobs[0] - 32768);
	const uint16_t tone = half_mode ? knobs[0] : knobs[1];
	const auto snappy = std::min(static_cast<uint16_t>((half_mode ? knobs[1] : knobs[2]) >> 1U), uint16_t{28672});
	const uint16_t decay = half_mode ? 32768 : knobs[3];
	const int32_t base = (52 << 7) + (static_cast<int32_t>(frequency) * 896 >> 15);

	SnareDrumSettings s{};
	s.ex1_up = strike(0, 1536, sample_rate);
	s.ex1_down = strike(48, 3072, sample_rate, level(2621));
	s.ex2 = strike(48, 1200, sample_rate, level(13107));
	s.noise_env = strike(0, 4092U + (decay >> 14U), sample_rate);
	s.body1 = svf<1>(base, 29000 + (decay >> 5U), 0.F, sample_rate, ChamberlinSvfMode::BAND);
	s.body2 = svf<1>(base + (12 << 7), 26500 + (decay >> 5U), 0.F, sample_rate, ChamberlinSvfMode::BAND);
	s.noise = svf<1>(base + (48 << 7), 2000, 0.F, sample_rate, ChamberlinSvfMode::BAND);
	s.ex1_up_level = pulse_level(15 * 32768, 1536, sample_rate);
	s.ex1_down_level = pulse_level(-32768, 3072, sample_rate);
	s.ex2_level = pulse_level(13107, 1200, sample_rate);
	s.noise_level = pulse_level(512 + snappy, 4092U + (decay >> 14U), sample_rate);
	s.gain1 = level(22000 - (tone >> 2U));
	s.gain2 = level(22000 + (tone >> 2U));
	return s;
}

HatSettings hat(f32 sample_rate) {
	HatSettings s{};
	s.metal = {.hz = kHatHz, .level = level(4096), .sample_rate = sample_rate};
	s.noise = svf<2>(105 << 7, 24000, 0.F, sample_rate, ChamberlinSvfMode::BAND);
	s.coloration = svf<2>(110 << 7, 0, 0.F, sample_rate, ChamberlinSvfMode::HIGH);
	s.vca = strike(0, 4093, sample_rate);
	// The level below folds MI's ≫ 4 and ≫ 14 in, an eighth of MI's envelope: its word is 3 bits finer here.
	s.vca.truncate_bits = kAnalogDrumWord - 3;
	// The MI original: envelope ≫ 4, then × filtered ≫ 14: env · filtered / 2^18 in its units, so 15 · 32768 / 8.
	s.vca_level = pulse_level(32768 * 15 / 8, 4093, sample_rate);
	return s;
}

std::array<uint16_t, 4> morph(uint16_t x, uint16_t y, bool sd_range) {
	const auto& map = sd_range ? kSdMap : kBdMap;
	std::array<uint16_t, 4> parameters{};
	const auto x_integral = static_cast<std::size_t>((x >> 14U) << 1U);
	const auto x_fractional = static_cast<uint16_t>(x << 2U);
	for (std::size_t i = 0; i < 4; ++i) {
		const uint16_t e = lerp16(map[x_integral][i], map[x_integral + 2][i], x_fractional);
		const uint16_t f = lerp16(map[x_integral + 1][i], map[x_integral + 3][i], x_fractional);
		parameters[i] = lerp16(e, f, y);
	}
	return parameters;
}

FmDrumSettings fm_drum(std::array<uint16_t, 4> knobs, bool half_mode, bool sd_range, f32 sample_rate) {
	const std::array<uint16_t, 4> p = half_mode ? morph(knobs[0], knobs[1], sd_range) : knobs;
	const uint16_t frequency = p[0];
	const auto fm_amount = static_cast<uint16_t>(((p[1] >> 2U) * 3U) >> 2U);
	const uint16_t decay = p[2];
	const uint32_t n = p[3];

	uint16_t aux_strength = 0;
	if (frequency <= 16384) {
		aux_strength = 1024;
	}
	else if (frequency <= 32768) {
		aux_strength = static_cast<uint16_t>(2048 - (frequency >> 4U));
	}
	const auto base = static_cast<uint16_t>((24 << 7) + (((72 << 7) * static_cast<uint32_t>(frequency)) >> 16U));
	const auto am_decay = static_cast<uint16_t>(16384 + (decay >> 1U));
	const auto fm_decay = static_cast<uint16_t>(8192 + (decay >> 2U));
	auto noise = static_cast<uint16_t>(n >= 32768 ? ((n - 32768) * (n - 32768)) >> 15U : 0U);
	noise = static_cast<uint16_t>((noise >> 2U) * 5U);
	const auto overdrive = static_cast<uint16_t>(n <= 32767 ? ((32767 - n) * (32767 - n)) >> 14U : 0U);

	FmDrumSettings s{};
	s.base_note = static_cast<f32>(base) / 128.F;
	s.fm_amount = static_cast<f32>(fm_amount) / 128.F;
	// The MI original adds aux_env · strength ≫ 15 in 1/128 semitone: strength / 64 semitones at the envelope's top.
	s.aux_strength = static_cast<f32>(aux_strength) / 64.F;
	s.am = {.time_s = env_time_s(am_decay), .sample_rate = sample_rate};
	s.fm = {.time_s = env_time_s(fm_decay), .sample_rate = sample_rate};
	s.aux = {.time_s = static_cast<f32>(4294967296.0 / (4473924.0 * kAnalogDrumRate)), .sample_rate = sample_rate};
	s.noise = from_float_round<31>(static_cast<f32>(noise) / 65536.F);
	s.overdrive = from_float_round<31>(static_cast<f32>(overdrive) / 65536.F);
	s.start_phase = (0x3FFFU * fm_amount) >> 16U;
	return s;
}

} // namespace deluge::dsp::fixed::analog_drum
