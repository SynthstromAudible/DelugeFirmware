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

#pragma once

/// @file
/// @brief MI's four drums as Mutable Instruments wrote them, with the stmlib pieces they use, for the checks of the
/// fixed drum kernels: MI's drums/{excitation,svf}.h, {bass_drum,snare_drum,high_hat,fm_drum}.{h,cc}, and stmlib's
/// CLIP, Interpolate824, Interpolate1022, Mix and Random. The arithmetic is MI's own, in MI's order; the tables come
/// from reference_mi_drums_tables.h. Two changes: stmlib's static Random is a @ref NoiseSource the caller may replace,
/// and every member starts at zero, as MI's global objects do (HighHat::Init never sets its phases; FmDrum::Init
/// never sets its aux phase or increment). Where MI's expression relies on two's-complement wrapping that C++ leaves
/// undefined, the wrap is spelled out in unsigned arithmetic, with the same bits.

#include "reference_mi_drums_tables.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

// NOLINTBEGIN
namespace deluge::dsp::test::mi_drums_ref {

// stmlib/stmlib.h
inline void clip(int32_t& x) {
	if (x < -32767) {
		x = -32767;
	}
	if (x > 32767) {
		x = 32767;
	}
}

// stmlib/utils/dsp.h
inline uint16_t Interpolate824(const uint16_t* table, uint32_t phase) {
	uint32_t a = table[phase >> 24];
	uint32_t b = table[(phase >> 24) + 1];
	return a + ((b - a) * static_cast<uint32_t>((phase >> 8) & 0xffff) >> 16);
}

inline int16_t Interpolate1022(const int16_t* table, uint32_t phase) {
	int32_t a = table[phase >> 22];
	int32_t b = table[(phase >> 22) + 1];
	return a + ((b - a) * static_cast<int32_t>((phase >> 6) & 0xffff) >> 16);
}

inline int16_t Mix(int16_t a, int16_t b, uint16_t balance) {
	return (a * (65535 - balance) + b * balance) >> 16;
}

/// @brief Where the drums take their noise: stmlib's Random::GetSample() in the MI original.
struct NoiseSource {
	virtual int16_t next() = 0;

protected:
	~NoiseSource() = default;
};

/// @brief stmlib's Random: state × 1664525 + 1013904223, seeded 0x21, a sample the high half of the state.
struct StmlibRandom final : NoiseSource {
	uint32_t state = 0x21;
	int16_t next() override {
		state = state * 1664525U + 1013904223U;
		return static_cast<int16_t>(state >> 16);
	}
};

// gate_processor.h
enum GateFlags : uint8_t {
	GATE_FLAG_LOW = 0,
	GATE_FLAG_HIGH = 1,
	GATE_FLAG_RISING = 2,
};
enum ControlMode { CONTROL_MODE_FULL, CONTROL_MODE_HALF };

// drums/excitation.h
class Excitation {
public:
	void Init() {
		delay_ = 0;
		decay_ = 4093;
		counter_ = 0;
		state_ = 0;
	}
	void set_delay(uint16_t delay) { delay_ = delay; }
	void set_decay(uint16_t decay) { decay_ = decay; }
	void Trigger(int32_t level) {
		level_ = level;
		counter_ = delay_ + 1;
	}
	bool done() { return counter_ == 0; }
	int32_t Process() {
		state_ = (state_ * decay_ >> 12);
		if (counter_ > 0) {
			--counter_;
			if (counter_ == 0) {
				state_ += level_ < 0 ? -level_ : level_;
			}
		}
		return level_ < 0 ? -state_ : state_;
	}

	uint32_t delay() const { return delay_; }
	uint32_t decay() const { return decay_; }

private:
	uint32_t delay_ = 0;
	uint32_t decay_ = 0;
	int32_t counter_ = 0;
	int32_t state_ = 0;
	int32_t level_ = 0;
};

// drums/svf.h
enum SvfMode { SVF_MODE_LP, SVF_MODE_BP, SVF_MODE_HP };

class Svf {
public:
	void Init() {
		lp_ = 0;
		bp_ = 0;
		frequency_ = 33 << 7;
		resonance_ = 16384;
		dirty_ = true;
		punch_ = 0;
	}
	void set_frequency(int16_t frequency) {
		dirty_ = dirty_ || (frequency_ != frequency);
		frequency_ = frequency;
	}
	void set_resonance(int16_t resonance) {
		resonance_ = resonance;
		dirty_ = true;
	}
	void set_punch(uint16_t punch) { punch_ = (static_cast<uint32_t>(punch) * punch) >> 24; }

	template <SvfMode mode>
	int32_t Process(int32_t in) {
		if (dirty_) {
			// frequency_ << 17 and resonance_ << 17, wrapping as the Cortex-M4 does.
			f_ = Interpolate824(lut_svf_cutoff, static_cast<uint32_t>(frequency_) << 17);
			damp_ = Interpolate824(lut_svf_damp, static_cast<uint32_t>(resonance_) << 17);
			dirty_ = false;
		}
		int32_t f = f_;
		int32_t damp = damp_;
		if (punch_) {
			int32_t punch_signal = lp_ > 4096 ? lp_ : 2048;
			f += ((punch_signal >> 4) * punch_) >> 9;
			damp += ((punch_signal - 2048) >> 3);
		}
		int32_t notch = in - (bp_ * damp >> 15);
		lp_ += f * bp_ >> 15;
		clip(lp_);
		int32_t hp = notch - lp_;
		bp_ += f * hp >> 15;
		clip(bp_);
		return mode == SVF_MODE_BP ? bp_ : (mode == SVF_MODE_HP ? hp : lp_);
	}

	int16_t frequency() const { return frequency_; }
	int16_t resonance() const { return resonance_; }
	int32_t punch() const { return punch_; }

private:
	bool dirty_ = false;
	int16_t frequency_ = 0;
	int16_t resonance_ = 0;
	int32_t punch_ = 0;
	int32_t f_ = 0;
	int32_t damp_ = 0;
	int32_t lp_ = 0;
	int32_t bp_ = 0;
};

// drums/bass_drum.{h,cc}
class BassDrum {
public:
	void Init() {
		pulse_up_.Init();
		pulse_down_.Init();
		attack_fm_.Init();
		resonator_.Init();
		pulse_up_.set_delay(0);
		pulse_up_.set_decay(3340);
		pulse_down_.set_delay(1.0e-3 * 48000);
		pulse_down_.set_decay(3072);
		attack_fm_.set_delay(4.0e-3 * 48000);
		attack_fm_.set_decay(4093);
		resonator_.set_punch(32768);
		set_frequency(0);
		set_decay(32768);
		set_tone(32768);
		set_punch(65535);
		lp_state_ = 0;
	}

	void Configure(const uint16_t* parameter, ControlMode control_mode) {
		if (control_mode == CONTROL_MODE_HALF) {
			set_frequency(0);
			set_punch(40000);
			set_tone(8192 + (parameter[0] >> 1));
			set_decay(parameter[1]);
		}
		else {
			set_frequency(parameter[0] - 32768);
			set_punch(parameter[1]);
			set_tone(parameter[2]);
			set_decay(parameter[3]);
		}
	}
	void set_frequency(int16_t frequency) { frequency_ = (31 << 7) + (static_cast<int32_t>(frequency) * 896 >> 15); }
	void set_decay(uint16_t decay) {
		uint32_t scaled;
		uint32_t squared;
		scaled = 65535 - decay;
		squared = scaled * scaled >> 16;
		scaled = squared * scaled >> 18;
		resonator_.set_resonance(32768 - 128 - scaled);
	}
	void set_tone(uint16_t tone) {
		uint32_t coefficient = tone;
		coefficient = coefficient * coefficient >> 16;
		lp_coefficient_ = 512 + (coefficient >> 2) * 3;
	}
	void set_punch(uint16_t punch) { resonator_.set_punch(static_cast<uint32_t>(punch) * punch >> 16); }

	void Process(const GateFlags* gate_flags, int16_t* out, size_t size) {
		while (size--) {
			GateFlags gate_flag = *gate_flags++;
			if (gate_flag & GATE_FLAG_RISING) {
				pulse_up_.Trigger(12 * 32768 * 0.7);
				pulse_down_.Trigger(-19662 * 0.7);
				attack_fm_.Trigger(18000);
			}
			int32_t excitation = 0;
			excitation += pulse_up_.Process();
			excitation += !pulse_down_.done() ? 16384 : 0;
			excitation += pulse_down_.Process();
			attack_fm_.Process();
			resonator_.set_frequency(frequency_ + (attack_fm_.done() ? 0 : 17 << 7));
			int32_t resonator_output = (excitation >> 4) + resonator_.template Process<SVF_MODE_BP>(excitation);
			lp_state_ += (resonator_output - lp_state_) * lp_coefficient_ >> 15;
			int32_t output = lp_state_;
			clip(output);
			*out++ = output;
		}
	}

	int32_t frequency() const { return frequency_; }
	int32_t lp_coefficient() const { return lp_coefficient_; }
	const Svf& resonator() const { return resonator_; }

private:
	Excitation pulse_up_;
	Excitation pulse_down_;
	Excitation attack_fm_;
	Svf resonator_;
	int32_t frequency_ = 0;
	int32_t lp_coefficient_ = 0;
	int32_t lp_state_ = 0;
};

// drums/snare_drum.{h,cc}
class SnareDrum {
public:
	explicit SnareDrum(NoiseSource& noise) : random_{&noise} {}

	void Init() {
		excitation_1_up_.Init();
		excitation_1_up_.set_delay(0);
		excitation_1_up_.set_decay(1536);
		excitation_1_down_.Init();
		excitation_1_down_.set_delay(1e-3 * 48000);
		excitation_1_down_.set_decay(3072);
		excitation_2_.Init();
		excitation_2_.set_delay(1e-3 * 48000);
		excitation_2_.set_decay(1200);
		excitation_noise_.Init();
		excitation_noise_.set_delay(0);
		body_1_.Init();
		body_2_.Init();
		noise_.Init();
		noise_.set_resonance(2000);
		set_tone(0);
		set_snappy(32768);
		set_decay(32768);
		set_frequency(0);
	}

	void Configure(const uint16_t* parameter, ControlMode control_mode) {
		if (control_mode == CONTROL_MODE_HALF) {
			set_frequency(0);
			set_decay(32768);
			set_tone(parameter[0]);
			set_snappy(parameter[1]);
		}
		else {
			set_frequency(parameter[0] - 32768);
			set_tone(parameter[1]);
			set_snappy(parameter[2]);
			set_decay(parameter[3]);
		}
	}
	void set_tone(uint16_t tone) {
		gain_1_ = 22000 - (tone >> 2);
		gain_2_ = 22000 + (tone >> 2);
	}
	void set_snappy(uint16_t snappy) {
		snappy >>= 1;
		if (snappy >= 28672) {
			snappy = 28672;
		}
		snappy_ = 512 + snappy;
	}
	void set_decay(uint16_t decay) {
		body_1_.set_resonance(29000 + (decay >> 5));
		body_2_.set_resonance(26500 + (decay >> 5));
		excitation_noise_.set_decay(4092 + (decay >> 14));
	}
	void set_frequency(int16_t frequency) {
		int16_t base_note = 52 << 7;
		int32_t transposition = frequency;
		base_note += transposition * 896 >> 15;
		body_1_.set_frequency(base_note);
		body_2_.set_frequency(base_note + (12 << 7));
		noise_.set_frequency(base_note + (48 << 7));
	}

	void Process(const GateFlags* gate_flags, int16_t* out, size_t size) {
		while (size--) {
			GateFlags gate_flag = *gate_flags++;
			if (gate_flag & GATE_FLAG_RISING) {
				excitation_1_up_.Trigger(15 * 32768);
				excitation_1_down_.Trigger(-1 * 32768);
				excitation_2_.Trigger(13107);
				excitation_noise_.Trigger(snappy_);
			}
			int32_t excitation_1 = 0;
			excitation_1 += excitation_1_up_.Process();
			excitation_1 += excitation_1_down_.Process();
			excitation_1 += !excitation_1_down_.done() ? 2621 : 0;
			int32_t body_1 = body_1_.template Process<SVF_MODE_BP>(excitation_1) + (excitation_1 >> 4);
			int32_t excitation_2 = 0;
			excitation_2 += excitation_2_.Process();
			excitation_2 += !excitation_2_.done() ? 13107 : 0;
			int32_t body_2 = body_2_.template Process<SVF_MODE_BP>(excitation_2) + (excitation_2 >> 4);
			int32_t noise_sample = random_->next();
			int32_t noise = noise_.template Process<SVF_MODE_BP>(noise_sample);
			int32_t noise_envelope = excitation_noise_.Process();
			int32_t sd = 0;
			sd += body_1 * gain_1_ >> 15;
			sd += body_2 * gain_2_ >> 15;
			sd += noise_envelope * noise >> 15;
			clip(sd);
			*out++ = sd;
		}
	}

	int32_t gain_1() const { return gain_1_; }
	int32_t gain_2() const { return gain_2_; }
	uint16_t snappy() const { return snappy_; }
	const Svf& body_1() const { return body_1_; }
	const Svf& body_2() const { return body_2_; }
	const Svf& noise() const { return noise_; }
	const Excitation& excitation_noise() const { return excitation_noise_; }

private:
	NoiseSource* random_;
	Excitation excitation_1_up_;
	Excitation excitation_1_down_;
	Excitation excitation_2_;
	Excitation excitation_noise_;
	Svf body_1_;
	Svf body_2_;
	Svf noise_;
	int32_t gain_1_ = 0;
	int32_t gain_2_ = 0;
	uint16_t snappy_ = 0;
};

// drums/high_hat.{h,cc}
class HighHat {
public:
	void Init() {
		noise_.Init();
		noise_.set_frequency(105 << 7); // 8kHz
		noise_.set_resonance(24000);
		vca_coloration_.Init();
		vca_coloration_.set_frequency(110 << 7); // 13kHz
		vca_coloration_.set_resonance(0);
		vca_envelope_.Init();
		vca_envelope_.set_delay(0);
		vca_envelope_.set_decay(4093);
	}
	void Configure(const uint16_t* /*parameter*/, ControlMode /*control_mode*/) {}

	void Process(const GateFlags* gate_flags, int16_t* out, size_t size) {
		while (size--) {
			GateFlags gate_flag = *gate_flags++;
			if (gate_flag & GATE_FLAG_RISING) {
				vca_envelope_.Trigger(32768 * 15);
			}
			phase_[0] += 48318382;
			phase_[1] += 71582788;
			phase_[2] += 37044092;
			phase_[3] += 54313440;
			phase_[4] += 66214079;
			phase_[5] += 93952409;
			int16_t noise = 0;
			noise += phase_[0] >> 31;
			noise += phase_[1] >> 31;
			noise += phase_[2] >> 31;
			noise += phase_[3] >> 31;
			noise += phase_[4] >> 31;
			noise += phase_[5] >> 31;
			noise <<= 12;
			// Run the SVF at the double of the original sample rate for stability.
			int32_t filtered_noise = 0;
			filtered_noise += noise_.template Process<SVF_MODE_BP>(noise);
			filtered_noise += noise_.template Process<SVF_MODE_BP>(noise);
			// The 808-style VCA amplifies only the positive section of the signal.
			if (filtered_noise < 0) {
				filtered_noise = 0;
			}
			else if (filtered_noise > 32767) {
				filtered_noise = 32767;
			}
			int32_t envelope = vca_envelope_.Process() >> 4;
			int32_t vca_noise = envelope * filtered_noise >> 14;
			clip(vca_noise);
			int32_t hh = 0;
			hh += vca_coloration_.template Process<SVF_MODE_HP>(vca_noise);
			hh += vca_coloration_.template Process<SVF_MODE_HP>(vca_noise);
			hh <<= 1;
			clip(hh);
			*out++ = hh;
		}
	}

	/// The six squares' increments per sample at 48 kHz.
	static constexpr std::array<uint32_t, 6> kIncrements{48318382, 71582788, 37044092, 54313440, 66214079, 93952409};

private:
	Svf noise_;
	Svf vca_coloration_;
	Excitation vca_envelope_;
	uint32_t phase_[6] = {};
};

// drums/fm_drum.{h,cc}
inline constexpr uint16_t kHighestNote = 128 * 128;
inline constexpr uint16_t kPitchTableStart = 116 * 128;
inline constexpr uint16_t kOctave = 128 * 12;

inline constexpr uint16_t bd_map[10][4] = {
    {4096, 0, 65535, 32768},     {8192 + 4096, 0, 65535, 32768},

    {8192, 4096, 49512, 32768},  {8192, 16384, 40960, 32768},

    {10240, 4096, 24576, 32768}, {10240, 16384, 24576, 16384},

    {8192, 8192, 32768, 16384},  {8192, 24576, 49152, 8192},

    {4096, 16384, 40960, 16384}, {8192, 24576, 49152, 0},
};

inline constexpr uint16_t sd_map[10][4] = {
    {24576, 0, 24576, 36864}, {24576, 0, 16384, 65535},

    {28672, 0, 16384, 36864}, {28672, 0, 16384, 65535},

    {20488, 0, 32768, 57344}, {28672, 0, 24576, 65535},

    {20488, 0, 24576, 65535}, {28672, 0, 32768, 65535},

    {20488, 65535, 16384, 0}, {65535, 0, 8192, 32768},
};

class FmDrum {
public:
	explicit FmDrum(NoiseSource& noise) : random_{&noise} {}

	void Init() {
		phase_ = 0;
		fm_envelope_phase_ = 0xffffffff;
		am_envelope_phase_ = 0xffffffff;
		previous_sample_ = 0;
	}

	/// @brief The four parameters Morph hands Configure, without configuring.
	std::array<uint16_t, 4> morph_parameters(uint16_t x, uint16_t y) const {
		const uint16_t (*map)[4] = sd_range_ ? sd_map : bd_map;
		std::array<uint16_t, 4> parameters{};
		for (uint8_t i = 0; i < 4; ++i) {
			uint16_t x_integral = (x >> 14) << 1;
			uint16_t x_fractional = x << 2;
			uint16_t a = map[x_integral][i];
			uint16_t b = map[x_integral + 2][i];
			uint16_t c = map[x_integral + 1][i];
			uint16_t d = map[x_integral + 3][i];
			// (b − a) × x_fractional can leave int; the M4's multiply wraps.
			uint16_t e = a + (static_cast<int32_t>(static_cast<uint32_t>(b - a) * x_fractional) >> 16);
			uint16_t f = c + (static_cast<int32_t>(static_cast<uint32_t>(d - c) * x_fractional) >> 16);
			parameters[i] = e + (static_cast<int32_t>(static_cast<uint32_t>(f - e) * y) >> 16);
		}
		return parameters;
	}
	void Morph(uint16_t x, uint16_t y) {
		const std::array<uint16_t, 4> parameters = morph_parameters(x, y);
		Configure(parameters.data(), CONTROL_MODE_FULL);
	}
	void Configure(const uint16_t* parameter, ControlMode control_mode) {
		if (control_mode == CONTROL_MODE_HALF) {
			Morph(parameter[0], parameter[1]);
		}
		else {
			set_frequency(parameter[0]);
			set_fm_amount((parameter[1] >> 2) * 3);
			set_decay(parameter[2]);
			set_noise(parameter[3]);
		}
	}
	void set_sd_range(bool sd_range) { sd_range_ = sd_range; }
	void set_frequency(uint16_t frequency) {
		if (frequency <= 16384) {
			aux_envelope_strength_ = 1024;
		}
		else if (frequency <= 32768) {
			aux_envelope_strength_ = 2048 - (frequency >> 4);
		}
		else {
			aux_envelope_strength_ = 0;
		}
		frequency_ = (24 << 7) + ((72 << 7) * frequency >> 16);
	}
	void set_fm_amount(uint16_t fm_amount) { fm_amount_ = fm_amount >> 2; }
	void set_decay(uint16_t decay) {
		am_decay_ = 16384 + (decay >> 1);
		fm_decay_ = 8192 + (decay >> 2);
	}
	void set_noise(uint16_t noise) {
		uint32_t n = noise;
		noise_ = noise >= 32768 ? ((n - 32768) * (n - 32768) >> 15) : 0;
		noise_ = (noise_ >> 2) * 5;
		overdrive_ = noise <= 32767 ? ((32767 - n) * (32767 - n) >> 14) : 0;
	}

	static uint32_t ComputeEnvelopeIncrement(uint16_t decay) {
		uint32_t a = lut_env_increments[decay >> 8];
		uint32_t b = lut_env_increments[(decay >> 8) + 1];
		return a - ((a - b) * (decay & 0xff) >> 8);
	}
	static uint32_t ComputePhaseIncrement(int16_t midi_pitch) {
		if (midi_pitch >= kHighestNote) {
			midi_pitch = kHighestNote - 1;
		}
		int32_t ref_pitch = midi_pitch;
		ref_pitch -= kPitchTableStart;
		size_t num_shifts = 0;
		while (ref_pitch < 0) {
			ref_pitch += kOctave;
			++num_shifts;
		}
		uint32_t a = lut_oscillator_increments[ref_pitch >> 4];
		uint32_t b = lut_oscillator_increments[(ref_pitch >> 4) + 1];
		uint32_t phase_increment = a + (static_cast<int32_t>(b - a) * (ref_pitch & 0xf) >> 4);
		phase_increment >>= num_shifts;
		return phase_increment;
	}

	void Process(const GateFlags* gate_flags, int16_t* out, size_t size) {
		uint32_t am_envelope_increment = ComputeEnvelopeIncrement(am_decay_);
		uint32_t fm_envelope_increment = ComputeEnvelopeIncrement(fm_decay_);
		uint32_t phase = phase_;
		uint32_t fm_envelope_phase = fm_envelope_phase_;
		uint32_t am_envelope_phase = am_envelope_phase_;
		uint32_t aux_envelope_phase = aux_envelope_phase_;
		uint32_t phase_increment = phase_increment_;
		while (size--) {
			GateFlags gate_flag = *gate_flags++;
			if (gate_flag & GATE_FLAG_RISING) {
				fm_envelope_phase = 0;
				am_envelope_phase = 0;
				aux_envelope_phase = 0;
				phase = 0x3fff * fm_amount_ >> 16;
			}
			fm_envelope_phase += fm_envelope_increment;
			if (fm_envelope_phase < fm_envelope_increment) {
				fm_envelope_phase = 0xffffffff;
			}
			aux_envelope_phase += 4473924;
			if (aux_envelope_phase < 4473924) {
				aux_envelope_phase = 0xffffffff;
			}
			if ((size & 3) == 0) {
				uint32_t aux_envelope = 65535 - Interpolate824(lut_env_expo, aux_envelope_phase);
				uint32_t fm_envelope = 65535 - Interpolate824(lut_env_expo, fm_envelope_phase);
				phase_increment =
				    ComputePhaseIncrement(frequency_ + (fm_envelope * fm_amount_ >> 16)
				                          + (aux_envelope * aux_envelope_strength_ >> 15) + (previous_sample_ >> 6));
				last_pitch_ =
				    static_cast<int16_t>(frequency_ + (fm_envelope * fm_amount_ >> 16)
				                         + (aux_envelope * aux_envelope_strength_ >> 15) + (previous_sample_ >> 6));
			}
			phase += phase_increment;
			int16_t mix = Interpolate1022(wav_sine, phase);
			if (noise_) {
				mix = Mix(mix, random_->next(), noise_);
			}
			am_envelope_phase += am_envelope_increment;
			if (am_envelope_phase < am_envelope_increment) {
				am_envelope_phase = 0xffffffff;
			}
			uint32_t am_envelope = 65535 - Interpolate824(lut_env_expo, am_envelope_phase);
			mix = mix * am_envelope >> 16;
			if (overdrive_) {
				// (int32_t(mix) << 16) + (1L << 31), with the M4's wrap.
				uint32_t phi = (static_cast<uint32_t>(static_cast<int32_t>(mix)) << 16) + 0x80000000U;
				int16_t overdriven = Interpolate1022(wav_overdrive, phi);
				mix = Mix(mix, overdriven, overdrive_);
			}
			previous_sample_ = mix;
			*out++ = mix;
			last_increment_ = phase_increment;
		}
		phase_ = phase;
		fm_envelope_phase_ = fm_envelope_phase;
		am_envelope_phase_ = am_envelope_phase;
		aux_envelope_phase_ = aux_envelope_phase;
		phase_increment_ = phase_increment;
	}

	uint16_t aux_envelope_strength() const { return aux_envelope_strength_; }
	uint16_t frequency() const { return frequency_; }
	uint16_t fm_amount() const { return fm_amount_; }
	uint16_t am_decay() const { return am_decay_; }
	uint16_t fm_decay() const { return fm_decay_; }
	uint16_t noise() const { return noise_; }
	uint16_t overdrive() const { return overdrive_; }
	/// The increment the last sample advanced by.
	uint32_t last_increment() const { return last_increment_; }
	/// The pitch (1/128 semitone) the last grid update computed, before the clamp to kHighestNote − 1.
	int16_t last_pitch() const { return last_pitch_; }

private:
	NoiseSource* random_;
	bool sd_range_ = false;
	uint16_t aux_envelope_strength_ = 0;
	uint16_t frequency_ = 0;
	uint16_t fm_amount_ = 0;
	uint16_t am_decay_ = 0;
	uint16_t fm_decay_ = 0;
	uint16_t noise_ = 0;
	uint16_t overdrive_ = 0;
	int16_t previous_sample_ = 0;
	uint32_t phase_ = 0;
	uint32_t fm_envelope_phase_ = 0;
	uint32_t am_envelope_phase_ = 0;
	uint32_t aux_envelope_phase_ = 0;
	uint32_t phase_increment_ = 0;
	uint32_t last_increment_ = 0;
	int16_t last_pitch_ = 0;
};

/// @brief The drums @ref render plays.
enum class Drum : uint8_t { BASS, SNARE, HAT, FM_BD, FM_SD };

/// @brief Render @p n samples of @p d, freshly initialised and configured from @p params, in MI's 4-sample blocks:
/// GATE_FLAG_RISING on each sample of @p trigger_samples (ascending), GATE_FLAG_HIGH otherwise.
/// @param noise The noise the snare and FM drum read; stmlib's generator, seeded 0x21, when null.
/// @details FM_SD sets set_sd_range(true), which only changes half mode's morph map.
inline std::vector<int16_t> render(Drum d, std::array<uint16_t, 4> params, bool half_mode,
                                   std::span<const uint32_t> trigger_samples, std::size_t n,
                                   NoiseSource* noise = nullptr) {
	StmlibRandom stmlib_random;
	NoiseSource& source = noise != nullptr ? *noise : stmlib_random;
	const ControlMode mode = half_mode ? CONTROL_MODE_HALF : CONTROL_MODE_FULL;
	std::vector<int16_t> out(n);
	auto run = [&](auto& drum) {
		drum.Init();
		drum.Configure(params.data(), mode);
		std::size_t next = 0;
		for (std::size_t i = 0; i < n; i += 4) {
			const std::size_t size = n - i < 4 ? n - i : 4;
			GateFlags flags[4];
			for (std::size_t k = 0; k < size; ++k) {
				const bool rising = next < trigger_samples.size() && trigger_samples[next] == i + k;
				next += rising ? 1 : 0;
				flags[k] = rising ? static_cast<GateFlags>(GATE_FLAG_RISING | GATE_FLAG_HIGH) : GATE_FLAG_HIGH;
			}
			drum.Process(flags, &out[i], size);
		}
	};
	switch (d) {
	case Drum::BASS: {
		BassDrum drum;
		run(drum);
		break;
	}
	case Drum::SNARE: {
		SnareDrum drum{source};
		run(drum);
		break;
	}
	case Drum::HAT: {
		HighHat drum;
		run(drum);
		break;
	}
	case Drum::FM_BD:
	case Drum::FM_SD: {
		FmDrum drum{source};
		drum.set_sd_range(d == Drum::FM_SD);
		run(drum);
		break;
	}
	}
	return out;
}

} // namespace deluge::dsp::test::mi_drums_ref
// NOLINTEND
