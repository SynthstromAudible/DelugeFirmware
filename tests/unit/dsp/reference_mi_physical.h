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

/// @file
/// @brief MI's modal resonator and string as Mutable Instruments wrote them, with the stmlib pieces they use, for the
/// host-only character check (mi_physical_reference_spec.cpp). Heavily based on Mutable Instruments' code, copyright
/// 2014–2015 Emilie Gillet (MIT License):
/// stmlib/dsp/{filter,delay_line,cosine_oscillator,parameter_interpolator,dsp}.h, MI's dsp/{resonator,string}.{h,cc}.
/// Trimmed to what the check runs: SemitonesToRatio is 2^(x/12) through std::pow rather than MI's two lookup tables
/// (which equal it to about 1e-6), and the tables come from mi_modal_resonator_tables.h.

#include "mi_modal_resonator_tables.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace mi_reference {

inline constexpr float kPi = 3.14159265358979323846f;

inline float Interpolate(const float* table, float index, float size) {
	index *= size;
	const auto integral = static_cast<int32_t>(index);
	const float fractional = index - static_cast<float>(integral);
	const float a = table[integral];
	const float b = table[integral + 1];
	return a + ((b - a) * fractional);
}

inline float SemitonesToRatio(float semitones) {
	return std::pow(2.f, semitones / 12.f);
}

inline float Crossfade(float a, float b, float fade) {
	return a + ((b - a) * fade);
}

enum FrequencyApproximation { FREQUENCY_FAST, FREQUENCY_ACCURATE };

template <FrequencyApproximation approximation>
inline float Tan(float f) {
	if constexpr (approximation == FREQUENCY_FAST) {
		const float a = 3.260e-01f * kPi * kPi * kPi;
		const float b = 1.823e-01f * kPi * kPi * kPi * kPi * kPi;
		const float f2 = f * f;
		return f * (kPi + (f2 * (a + (b * f2))));
	}
	else {
		const float pi3 = kPi * kPi * kPi;
		const float pi5 = pi3 * kPi * kPi;
		const float pi7 = pi5 * kPi * kPi;
		const float pi9 = pi7 * kPi * kPi;
		const float pi11 = pi9 * kPi * kPi;
		const float a = 3.333314036e-01f * pi3;
		const float b = 1.333923995e-01f * pi5;
		const float c = 5.33740603e-02f * pi7;
		const float d = 2.900525e-03f * pi9;
		const float e = 9.5168091e-03f * pi11;
		const float f2 = f * f;
		return f * (kPi + (f2 * (a + (f2 * (b + (f2 * (c + (f2 * (d + (f2 * e))))))))));
	}
}

/// stmlib::Svf.
class Svf {
public:
	template <FrequencyApproximation approximation>
	void set_f_q(float f, float resonance) {
		g_ = Tan<approximation>(f);
		r_ = 1.f / resonance;
		h_ = 1.f / (1.f + (r_ * g_) + (g_ * g_));
	}
	/// One sample; @p low selects the low-pass output, else the band-pass.
	float Process(float in, bool low) {
		const float hp = (in - (r_ * state_1_) - (g_ * state_1_) - state_2_) * h_;
		const float bp = (g_ * hp) + state_1_;
		state_1_ = (g_ * hp) + bp;
		const float lp = (g_ * bp) + state_2_;
		state_2_ = (g_ * bp) + lp;
		return low ? lp : bp;
	}

private:
	float g_ = 0.f;
	float r_ = 0.f;
	float h_ = 0.f;
	float state_1_ = 0.f;
	float state_2_ = 0.f;
};

/// stmlib::DelayLine<float, L>.
template <std::size_t L>
class DelayLine {
public:
	void Write(float sample) {
		line_[write_ptr_] = sample;
		write_ptr_ = (write_ptr_ - 1 + L) % L;
	}
	float Allpass(float sample, std::size_t delay, float coefficient) {
		const float read = line_[(write_ptr_ + delay) % L];
		const float write = sample + (coefficient * read);
		Write(write);
		return (-write * coefficient) + read;
	}
	[[nodiscard]] float Read(float delay) const {
		const auto integral = static_cast<std::size_t>(delay);
		const float fractional = delay - static_cast<float>(integral);
		const float a = line_[(write_ptr_ + integral) % L];
		const float b = line_[(write_ptr_ + integral + 1) % L];
		return a + ((b - a) * fractional);
	}
	[[nodiscard]] float ReadHermite(float delay) const {
		const auto integral = static_cast<int32_t>(delay);
		const float f = delay - static_cast<float>(integral);
		const auto t = static_cast<int32_t>(write_ptr_ + static_cast<std::size_t>(integral) + L);
		const float xm1 = line_[static_cast<std::size_t>(t - 1) % L];
		const float x0 = line_[static_cast<std::size_t>(t) % L];
		const float x1 = line_[static_cast<std::size_t>(t + 1) % L];
		const float x2 = line_[static_cast<std::size_t>(t + 2) % L];
		const float c = (x1 - xm1) * 0.5f;
		const float v = x0 - x1;
		const float w = c + v;
		const float a = w + v + ((x2 - x0) * 0.5f);
		const float b_neg = w + a;
		return ((((a * f) - b_neg) * f + c) * f) + x0;
	}

private:
	std::size_t write_ptr_ = 0;
	float line_[L] = {};
};

/// stmlib::ParameterInterpolator.
class ParameterInterpolator {
public:
	ParameterInterpolator(float* state, float new_value, std::size_t size)
	    : state_(state), value_(*state), increment_((new_value - *state) / static_cast<float>(size)) {}
	ParameterInterpolator(const ParameterInterpolator&) = delete;
	ParameterInterpolator& operator=(const ParameterInterpolator&) = delete;
	~ParameterInterpolator() { *state_ = value_; }
	float Next() {
		value_ += increment_;
		return value_;
	}

private:
	float* state_;
	float value_;
	float increment_;
};

/// stmlib::CosineOscillator, approximate.
class CosineOscillator {
public:
	void InitApproximate(float frequency) {
		float sign = 16.f;
		frequency -= 0.25f;
		if (frequency < 0.f) {
			frequency = -frequency;
		}
		else if (frequency > 0.5f) {
			frequency -= 0.5f;
		}
		else {
			sign = -16.f;
		}
		iir_coefficient_ = sign * frequency * (1.f - (2.f * frequency));
		initial_amplitude_ = iir_coefficient_ * 0.25f;
		Start();
	}
	void Start() {
		y1_ = initial_amplitude_;
		y0_ = 0.5f;
	}
	float Next() {
		const float temp = y0_;
		y0_ = (iir_coefficient_ * y0_) - y1_;
		y1_ = temp;
		return temp + 0.5f;
	}

private:
	float y1_ = 0.f;
	float y0_ = 0.f;
	float iir_coefficient_ = 0.f;
	float initial_amplitude_ = 0.f;
};

/// MI's Resonator.
class Resonator {
public:
	static constexpr int32_t kMaxModes = 64;
	void Init() {
		frequency_ = 220.f / 48000.f;
		structure_ = 0.25f;
		brightness_ = 0.5f;
		damping_ = 0.3f;
		position_ = 0.999f;
		previous_position_ = 0.f;
		resolution_ = kMaxModes;
	}
	void set_frequency(float f) { frequency_ = f; }
	void set_structure(float s) { structure_ = s; }
	void set_brightness(float b) { brightness_ = b; }
	void set_damping(float d) { damping_ = d; }
	void set_position(float p) { position_ = p; }
	void set_resolution(int32_t r) { resolution_ = std::min(r - (r & 1), kMaxModes); }

	int32_t ComputeFilters() {
		float stiffness = Interpolate(mi_modal_resonator_tables::kStiffness.data(), structure_, 256.f);
		float harmonic = frequency_;
		float stretch_factor = 1.f;
		float q = 500.f * Interpolate(mi_modal_resonator_tables::kFourDecades.data(), damping_, 256.f);
		float brightness_attenuation = 1.f - structure_;
		brightness_attenuation *= brightness_attenuation;
		brightness_attenuation *= brightness_attenuation;
		brightness_attenuation *= brightness_attenuation;
		const float brightness = brightness_ * (1.f - (0.2f * brightness_attenuation));
		float q_loss = (brightness * (2.f - brightness) * 0.85f) + 0.15f;
		const float q_loss_damping_rate = structure_ * (2.f - structure_) * 0.1f;
		int32_t num_modes = 0;
		for (int32_t i = 0; i < std::min(kMaxModes, resolution_); ++i) {
			float partial_frequency = harmonic * stretch_factor;
			if (partial_frequency >= 0.49f) {
				partial_frequency = 0.49f;
			}
			else {
				num_modes = i + 1;
			}
			f_[i].set_f_q<FREQUENCY_FAST>(partial_frequency, 1.f + (partial_frequency * q));
			stretch_factor += stiffness;
			if (stiffness < 0.f) {
				stiffness *= 0.93f;
			}
			else {
				stiffness *= 0.98f;
			}
			q_loss += q_loss_damping_rate * (1.f - q_loss);
			harmonic += frequency_;
			q *= q_loss;
		}
		return num_modes;
	}

	void Process(const float* in, float* out, float* aux, std::size_t size) {
		const int32_t num_modes = ComputeFilters();
		ParameterInterpolator position(&previous_position_, position_, size);
		while (size-- != 0) {
			CosineOscillator amplitudes;
			amplitudes.InitApproximate(position.Next());
			const float input = *in++ * 0.125f;
			float odd = 0.f;
			float even = 0.f;
			amplitudes.Start();
			for (int32_t i = 0; i < num_modes;) {
				odd += amplitudes.Next() * f_[i++].Process(input, false);
				even += amplitudes.Next() * f_[i++].Process(input, false);
			}
			*out++ = odd;
			*aux++ = even;
		}
	}

private:
	float frequency_ = 0.f;
	float structure_ = 0.f;
	float brightness_ = 0.f;
	float position_ = 0.f;
	float previous_position_ = 0.f;
	float damping_ = 0.f;
	int32_t resolution_ = kMaxModes;
	Svf f_[kMaxModes];
};

/// MI's DampingFilter.
class DampingFilter {
public:
	void Configure(float damping, float brightness, std::size_t size) {
		if (size == 0) {
			damping_ = damping;
			brightness_ = brightness;
			damping_increment_ = 0.f;
			brightness_increment_ = 0.f;
		}
		else {
			const float step = 1.f / static_cast<float>(size);
			damping_increment_ = (damping - damping_) * step;
			brightness_increment_ = (brightness - brightness_) * step;
		}
	}
	float Process(float x) {
		const float h0 = (1.f + brightness_) * 0.5f;
		const float h1 = (1.f - brightness_) * 0.25f;
		const float y = damping_ * ((h0 * x_) + (h1 * (x + x__)));
		x__ = x_;
		x_ = x;
		brightness_ += brightness_increment_;
		damping_ += damping_increment_;
		return y;
	}

private:
	float x_ = 0.f;
	float x__ = 0.f;
	float brightness_ = 0.f;
	float brightness_increment_ = 0.f;
	float damping_ = 0.f;
	float damping_increment_ = 0.f;
};

/// MI's String, at its 48 kHz; its dispersion noise from a seeded LCG in place of stmlib's Random.
class String {
public:
	static constexpr std::size_t kDelayLineSize = 2048;
	static constexpr float kSampleRate = 48000.f;

	/// MI's Init, at @p frequency rather than 220 Hz, so the first block does not glide from 220 Hz.
	void Init(bool enable_dispersion, float frequency) {
		enable_dispersion_ = enable_dispersion;
		frequency_ = frequency;
		dispersion_ = 0.25f;
		brightness_ = 0.5f;
		damping_ = 0.3f;
		position_ = 0.8f;
		delay_ = 1.f / frequency_;
		dc_pole_ = 1.f - (20.f / kSampleRate);
	}
	void set_frequency(float f) { frequency_ = f; }
	void set_dispersion(float d) { dispersion_ = d; }
	void set_brightness(float b) { brightness_ = b; }
	void set_damping(float d) { damping_ = d; }
	void set_position(float p) { position_ = p; }

	void Process(const float* in, float* out, float* aux, std::size_t size) {
		float delay = 1.f / frequency_;
		delay = std::clamp(delay, 4.f, static_cast<float>(kDelayLineSize) - 4.f);
		float src_ratio = delay * frequency_;
		if (src_ratio >= 0.9999f) {
			src_phase_ = 1.f;
			src_ratio = 1.f;
		}
		const float clamped_position = 0.5f - (0.98f * std::fabs(position_ - 0.5f));
		ParameterInterpolator delay_modulation(&delay_, delay, size);
		ParameterInterpolator position_modulation(&clamped_position_, clamped_position, size);
		ParameterInterpolator dispersion_modulation(&previous_dispersion_, dispersion_, size);
		const float lf_damping = damping_ * (2.f - damping_);
		const float rt60 = 0.07f * SemitonesToRatio(lf_damping * 96.f) * kSampleRate;
		const float rt60_base_2_12 = std::max(-120.f * delay / src_ratio / rt60, -127.f);
		float damping_coefficient = SemitonesToRatio(rt60_base_2_12);
		float brightness = brightness_ * brightness_;
		const float noise_filter = SemitonesToRatio((brightness_ - 1.f) * 48.f);
		float damping_cutoff = std::min(24.f + (damping_ * damping_ * 48.f) + (brightness_ * brightness_ * 24.f), 84.f);
		float damping_f = std::min(frequency_ * SemitonesToRatio(damping_cutoff), 0.499f);
		if (damping_ >= 0.95f) {
			const float to_infinite = 20.f * (damping_ - 0.95f);
			damping_coefficient += to_infinite * (1.f - damping_coefficient);
			brightness += to_infinite * (1.f - brightness);
			damping_f += to_infinite * (0.4999f - damping_f);
			damping_cutoff += to_infinite * (128.f - damping_cutoff);
		}
		fir_damping_filter_.Configure(damping_coefficient, brightness, size);
		iir_damping_filter_.set_f_q<FREQUENCY_ACCURATE>(damping_f, 0.5f);
		ParameterInterpolator damping_compensation_modulation(
		    &previous_damping_compensation_,
		    1.f - Interpolate(mi_modal_resonator_tables::kSvfShift.data(), damping_cutoff, 1.f), size);

		while (size-- != 0) {
			src_phase_ += src_ratio;
			if (src_phase_ > 1.f) {
				src_phase_ -= 1.f;
				float delay = delay_modulation.Next();
				const float comb_delay = delay * position_modulation.Next();
				delay *= damping_compensation_modulation.Next();
				delay -= 1.f;
				float s = 0.f;
				if (enable_dispersion_) {
					float noise = (2.f * random()) - 1.f;
					noise *= 1.f / (0.2f + noise_filter);
					dispersion_noise_ += noise_filter * (noise - dispersion_noise_);
					const float dispersion = dispersion_modulation.Next();
					const float stretch_point = dispersion <= 0.f ? 0.f : dispersion * (2.f - dispersion) * 0.475f;
					float noise_amount = dispersion > 0.75f ? 4.f * (dispersion - 0.75f) : 0.f;
					float bridge_curving = dispersion < 0.f ? -dispersion : 0.f;
					noise_amount = noise_amount * noise_amount * 0.025f;
					const float ac_blocking_amount = bridge_curving;
					bridge_curving = bridge_curving * bridge_curving * 0.01f;
					const float ap_gain = -0.618f * dispersion / (0.15f + std::fabs(dispersion));
					float delay_fm = 1.f;
					delay_fm += dispersion_noise_ * noise_amount;
					delay_fm -= curved_bridge_ * bridge_curving;
					delay *= delay_fm;
					const float ap_delay = delay * stretch_point;
					const float main_delay = delay - ap_delay;
					if (ap_delay >= 4.f && main_delay >= 4.f) {
						s = string_.ReadHermite(main_delay);
						s = stretch_.Allpass(s, static_cast<std::size_t>(ap_delay), ap_gain);
					}
					else {
						s = string_.ReadHermite(delay);
					}
					float s_ac = s;
					const float old_x = dc_x_;
					dc_x_ = s_ac;
					dc_y_ = (dc_y_ * dc_pole_) + s_ac - old_x;
					s_ac = dc_y_;
					s += ac_blocking_amount * (s_ac - s);
					const float value = std::fabs(s) - 0.025f;
					const float sign = s > 0.f ? 1.f : -1.5f;
					curved_bridge_ = (std::fabs(value) + value) * sign;
				}
				else {
					s = string_.ReadHermite(delay);
				}
				s += *in;
				s = fir_damping_filter_.Process(s);
				s = iir_damping_filter_.Process(s, true);
				string_.Write(s);
				out_sample_[1] = out_sample_[0];
				aux_sample_[1] = aux_sample_[0];
				out_sample_[0] = s;
				aux_sample_[0] = string_.Read(comb_delay);
			}
			*out++ += Crossfade(out_sample_[1], out_sample_[0], src_phase_);
			*aux++ += Crossfade(aux_sample_[1], aux_sample_[0], src_phase_);
			in++;
		}
	}

private:
	float random() {
		rng_ = (rng_ * 1664525U) + 1013904223U;
		return static_cast<float>(rng_ >> 8) / 16777216.f;
	}

	bool enable_dispersion_ = false;
	float frequency_ = 0.f;
	float dispersion_ = 0.f;
	float brightness_ = 0.f;
	float damping_ = 0.f;
	float position_ = 0.f;
	float delay_ = 0.f;
	float clamped_position_ = 0.f;
	float previous_dispersion_ = 0.f;
	float previous_damping_compensation_ = 0.f;
	float dispersion_noise_ = 0.f;
	float curved_bridge_ = 0.f;
	float src_phase_ = 0.f;
	float out_sample_[2] = {};
	float aux_sample_[2] = {};
	float dc_pole_ = 0.f;
	float dc_x_ = 0.f;
	float dc_y_ = 0.f;
	uint32_t rng_ = 0x21U;
	DampingFilter fir_damping_filter_;
	Svf iir_damping_filter_;
	DelayLine<kDelayLineSize> string_;
	DelayLine<kDelayLineSize / 2> stretch_;
};

} // namespace mi_reference
