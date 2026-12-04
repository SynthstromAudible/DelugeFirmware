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
/// @brief MI's primitives as Mutable Instruments wrote them, with the stmlib pieces they use, for the host-only
/// character checks of the Macro kernels. Heavily based on Mutable Instruments' code, copyright 2016 Emilie Gillet
/// (2021 for the engine2 sources) (MIT License): stmlib/dsp/{dsp,polyblep,parameter_interpolator}.h and the
/// dsp sources each class names. The arithmetic is MI's own, in MI's order; the tables come from
/// reference_mi_macro_tables.h. Trimmed to what the checks run (no external FM, no through-zero FM).

#include "reference_mi_macro_tables.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>

// NOLINTBEGIN
namespace deluge::dsp::test::mi_macro_ref {

inline constexpr float kPi = 3.14159265358979323846f;

// stmlib/dsp/dsp.h

inline float Interpolate(const float* table, float index, float size) {
	index *= size;
	const auto index_integral = static_cast<int32_t>(index);
	const float index_fractional = index - static_cast<float>(index_integral);
	const float a = table[index_integral];
	const float b = table[index_integral + 1];
	return a + (b - a) * index_fractional;
}

inline float InterpolateHermite(const float* table, float index, float size) {
	index *= size;
	const auto index_integral = static_cast<int32_t>(index);
	const float index_fractional = index - static_cast<float>(index_integral);
	const float xm1 = table[index_integral - 1];
	const float x0 = table[index_integral + 0];
	const float x1 = table[index_integral + 1];
	const float x2 = table[index_integral + 2];
	const float c = (x1 - xm1) * 0.5f;
	const float v = x0 - x1;
	const float w = c + v;
	const float a = w + v + (x2 - x0) * 0.5f;
	const float b_neg = w + a;
	const float f = index_fractional;
	return (((a * f) - b_neg) * f + c) * f + x0;
}

inline float InterpolateWrap(const float* table, float index, float size) {
	index -= static_cast<float>(static_cast<int32_t>(index));
	index *= size;
	const auto index_integral = static_cast<int32_t>(index);
	const float index_fractional = index - static_cast<float>(index_integral);
	const float a = table[index_integral];
	const float b = table[index_integral + 1];
	return a + (b - a) * index_fractional;
}

inline float Crossfade(float a, float b, float fade) {
	return a + (b - a) * fade;
}

inline void Constrain(float& x, float lo, float hi) {
	if (x < lo) {
		x = lo;
	}
	else if (x > hi) {
		x = hi;
	}
}

// stmlib/dsp/polyblep.h

inline float ThisBlepSample(float t) {
	return 0.5f * t * t;
}

inline float NextBlepSample(float t) {
	t = 1.0f - t;
	return -0.5f * t * t;
}

inline float NextIntegratedBlepSample(float t) {
	const float t1 = 0.5f * t;
	const float t2 = t1 * t1;
	const float t4 = t2 * t2;
	return 0.1875f - t1 + 1.5f * t2 - t4;
}

inline float ThisIntegratedBlepSample(float t) {
	return NextIntegratedBlepSample(1.0f - t);
}

// stmlib/dsp/parameter_interpolator.h

class ParameterInterpolator {
public:
	ParameterInterpolator(float* state, float new_value, std::size_t size)
	    : state_{state}, value_{*state}, increment_{(new_value - *state) / static_cast<float>(size)} {}
	ParameterInterpolator(const ParameterInterpolator&) = delete;
	ParameterInterpolator& operator=(const ParameterInterpolator&) = delete;
	~ParameterInterpolator() { *state_ = value_; }

	float Next() {
		value_ += increment_;
		return value_;
	}
	float subsample(float t) const { return value_ + increment_ * t; }

private:
	float* state_;
	float value_;
	float increment_;
};

// dsp/oscillator/sine_oscillator.h (the table sines)

inline constexpr float kSineLUTSize = 512.0f;

inline float Sine(float phase) {
	return InterpolateWrap(mi_macro_ref_tables::lut_sine.data(), phase, kSineLUTSize);
}

inline float SineNoWrap(float phase) {
	return Interpolate(mi_macro_ref_tables::lut_sine.data(), phase, kSineLUTSize);
}

// With positive or negative phase modulation up to an index of 32 (sine_oscillator.h).
inline float SinePM(uint32_t phase, float pm) {
	const float max_uint32 = 4294967296.0f;
	const int max_index = 32;
	const float offset = float(max_index);
	const float scale = max_uint32 / float(max_index * 2);
	phase += static_cast<uint32_t>((pm + offset) * scale) * max_index * 2;
	const uint32_t integral = phase >> (32 - 9);
	const float fractional = static_cast<float>(phase << 9) / float(max_uint32);
	const float a = mi_macro_ref_tables::lut_sine[integral];
	const float b = mi_macro_ref_tables::lut_sine[integral + 1];
	return a + (b - a) * fractional;
}

// dsp/engine/fm_engine.cc: the inner loop's modulator and carrier, one step per sample at fixed settings (the
// engine's sub-oscillator and 4x downsampling left out).
class FmLoop {
public:
	void Init() {
		carrier_phase_ = 0;
		modulator_phase_ = 0;
		previous_sample_ = 0.0f;
	}

	float Next(float carrier_frequency, float modulator_frequency, float amount, float feedback) {
		const float max_uint32 = 4294967296.0f;
		const float phase_feedback = feedback < 0.0f ? 0.5f * feedback * feedback : 0.0f;
		const auto carrier_increment = static_cast<uint32_t>(max_uint32 * carrier_frequency);
		modulator_phase_ +=
		    static_cast<uint32_t>(max_uint32 * modulator_frequency * (1.0f + previous_sample_ * phase_feedback));
		carrier_phase_ += carrier_increment;
		const float modulator_fb = feedback > 0.0f ? 0.25f * feedback * feedback : 0.0f;
		const float modulator = SinePM(modulator_phase_, modulator_fb * previous_sample_);
		const float carrier = SinePM(carrier_phase_, amount * modulator);
		previous_sample_ += 0.05f * (carrier - previous_sample_);
		return carrier;
	}

private:
	uint32_t carrier_phase_;
	uint32_t modulator_phase_;
	float previous_sample_;
};

// stmlib/dsp/rsqrt.h
inline float fast_rsqrt_carmack(float x) {
	const float threehalfs = 1.5f;
	float y = x;
	uint32_t i = 0;
	std::memcpy(&i, &y, sizeof(i));
	i = 0x5f3759df - (i >> 1);
	std::memcpy(&y, &i, sizeof(y));
	const float x2 = x * 0.5f;
	y = y * (threehalfs - (x2 * y * y));
	return y;
}

// dsp/oscillator/sine_oscillator.h: FastSineOscillator, its NORMAL mode (x alone).
class FastSineOscillator {
public:
	void Init() {
		x_ = 1.0f;
		y_ = 0.0f;
		epsilon_ = 0.0f;
	}

	static float Fast2Sin(float f) {
		const float f_pi = f * kPi;
		return f_pi * (2.0f - (2.0f * 0.96f / 6.0f) * f_pi * f_pi);
	}

	void Render(float frequency, float* out, std::size_t size) {
		if (frequency >= 0.25f) {
			frequency = 0.25f;
		}
		ParameterInterpolator epsilon(&epsilon_, Fast2Sin(frequency), size);
		float x = x_;
		float y = y_;
		const float norm = x * x + y * y;
		if (norm <= 0.5f || norm >= 2.0f) {
			const float scale = fast_rsqrt_carmack(norm);
			x *= scale;
			y *= scale;
		}
		while (size--) {
			const float e = epsilon.Next();
			x += e * y;
			y -= e * x;
			*out++ = x;
		}
		x_ = x;
		y_ = y;
	}

private:
	float x_;
	float y_;
	float epsilon_;
};

// dsp/oscillator/harmonic_oscillator.h
template <int num_harmonics>
class HarmonicOscillator {
public:
	void Init() {
		phase_ = 0.0f;
		frequency_ = 0.0f;
		for (float& a : amplitude_) {
			a = 0.0f;
		}
	}

	template <int first_harmonic_index>
	void Render(float frequency, const float* amplitudes, float* out, std::size_t size) {
		if (frequency >= 0.5f) {
			frequency = 0.5f;
		}
		float targets[num_harmonics];
		float increments[num_harmonics];
		for (int i = 0; i < num_harmonics; ++i) {
			float f = frequency * static_cast<float>(first_harmonic_index + i);
			if (f >= 0.5f) {
				f = 0.5f;
			}
			targets[i] = amplitudes[i] * (1.0f - f * 2.0f);
			increments[i] = (targets[i] - amplitude_[i]) / static_cast<float>(size);
		}
		ParameterInterpolator fm(&frequency_, frequency, size);

		while (size--) {
			phase_ += fm.Next();
			if (phase_ >= 1.0f) {
				phase_ -= 1.0f;
			}
			const float two_x = 2.0f * SineNoWrap(phase_);
			float previous = 0.0f;
			float current = 0.0f;
			if (first_harmonic_index == 1) {
				previous = 1.0f;
				current = two_x * 0.5f;
			}
			else {
				const auto k = static_cast<float>(first_harmonic_index);
				previous = Sine(phase_ * (k - 1.0f) + 0.25f);
				current = Sine(phase_ * k);
			}
			float sum = 0.0f;
			for (int i = 0; i < num_harmonics; ++i) {
				amplitude_[i] += increments[i];
				sum += amplitude_[i] * current;
				const float temp = current;
				current = two_x * current - previous;
				previous = temp;
			}
			*out++ = sum;
		}
	}

private:
	float phase_;
	float frequency_;
	float amplitude_[num_harmonics];
};

// dsp/oscillator/grainlet_oscillator.h
class GrainletOscillator {
public:
	void Init() { SetState(0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f); }

	/// Test-only: the whole state, the interpolated parameters at what the next Render targets.
	void SetState(float carrier_phase, float formant_phase, float next_sample, float carrier_frequency,
	              float formant_frequency, float carrier_shape, float carrier_bleed) {
		carrier_phase_ = carrier_phase;
		formant_phase_ = formant_phase;
		next_sample_ = next_sample;
		carrier_frequency_ = carrier_frequency;
		formant_frequency_ = formant_frequency;
		carrier_shape_ = carrier_shape;
		carrier_bleed_ = carrier_bleed;
	}

	void Render(float carrier_frequency, float formant_frequency, float carrier_shape, float carrier_bleed, float* out,
	            std::size_t size) {
		if (carrier_frequency >= kMaxFrequencyGrain * 0.5f) {
			carrier_frequency = kMaxFrequencyGrain * 0.5f;
		}
		if (formant_frequency >= kMaxFrequencyGrain) {
			formant_frequency = kMaxFrequencyGrain;
		}
		ParameterInterpolator carrier_frequency_modulation(&carrier_frequency_, carrier_frequency, size);
		ParameterInterpolator formant_frequency_modulation(&formant_frequency_, formant_frequency, size);
		ParameterInterpolator carrier_shape_modulation(&carrier_shape_, carrier_shape, size);
		ParameterInterpolator carrier_bleed_modulation(&carrier_bleed_, carrier_bleed, size);

		float next_sample = next_sample_;
		while (size--) {
			float this_sample = next_sample;
			next_sample = 0.0f;
			const float f0 = carrier_frequency_modulation.Next();
			const float f1 = formant_frequency_modulation.Next();
			carrier_phase_ += f0;
			const bool reset = carrier_phase_ >= 1.0f;
			if (reset) {
				carrier_phase_ -= 1.0f;
				const float reset_time = carrier_phase_ / f0;
				const float before = Grainlet(1.0f, formant_phase_ + (1.0f - reset_time) * f1,
				                              carrier_shape_modulation.subsample(1.0f - reset_time),
				                              carrier_bleed_modulation.subsample(1.0f - reset_time));
				const float after = Grainlet(0.0f, 0.0f, carrier_shape_modulation.subsample(1.0f),
				                             carrier_bleed_modulation.subsample(1.0f));
				const float discontinuity = after - before;
				this_sample += discontinuity * ThisBlepSample(reset_time);
				next_sample += discontinuity * NextBlepSample(reset_time);
				formant_phase_ = reset_time * f1;
			}
			else {
				formant_phase_ += f1;
				if (formant_phase_ >= 1.0f) {
					formant_phase_ -= 1.0f;
				}
			}
			next_sample += Grainlet(carrier_phase_, formant_phase_, carrier_shape_modulation.Next(),
			                        carrier_bleed_modulation.Next());
			*out++ = this_sample;
		}
		next_sample_ = next_sample;
	}

private:
	static constexpr float kMaxFrequencyGrain = 0.25f;

	static float Carrier(float phase, float shape) {
		shape *= 3.0f;
		const auto shape_integral = static_cast<int32_t>(shape);
		const float shape_fractional = shape - static_cast<float>(shape_integral);
		float t = 1.0f - shape_fractional;
		if (shape_integral == 0) {
			phase = phase * (1.0f + t * t * t * 15.0f);
			if (phase >= 1.0f) {
				phase = 1.0f;
			}
			phase += 0.75f;
		}
		else if (shape_integral == 1) {
			const float breakpoint = 0.001f + 0.499f * t * t * t;
			if (phase < breakpoint) {
				phase *= (0.5f / breakpoint);
			}
			else {
				phase = 0.5f + (phase - breakpoint) * 0.5f / (1.0f - breakpoint);
			}
			phase += 0.75f;
		}
		else {
			t = 1.0f - t;
			phase = 0.25f + phase * (0.5f + t * t * t * 14.5f);
			if (phase >= 0.75f) {
				phase = 0.75f;
			}
		}
		return (Sine(phase) + 1.0f) * 0.25f;
	}

	static float Grainlet(float carrier_phase, float formant_phase, float shape, float bleed) {
		const float carrier = Carrier(carrier_phase, shape);
		const float formant = Sine(formant_phase);
		return carrier * (formant + bleed) / (1.0f + bleed);
	}

	float carrier_phase_;
	float formant_phase_;
	float next_sample_;
	float carrier_frequency_;
	float formant_frequency_;
	float carrier_shape_;
	float carrier_bleed_;
};

// dsp/oscillator/z_oscillator.h
class ZOscillator {
public:
	void Init() { SetState(0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f); }

	/// Test-only: the whole state, the interpolated parameters at what the next Render targets.
	void SetState(float carrier_phase, float discontinuity_phase, float formant_phase, float next_sample,
	              float carrier_frequency, float formant_frequency, float carrier_shape, float mode) {
		carrier_phase_ = carrier_phase;
		discontinuity_phase_ = discontinuity_phase;
		formant_phase_ = formant_phase;
		next_sample_ = next_sample;
		carrier_frequency_ = carrier_frequency;
		formant_frequency_ = formant_frequency;
		carrier_shape_ = carrier_shape;
		mode_ = mode;
	}

	void Render(float carrier_frequency, float formant_frequency, float carrier_shape, float mode, float* out,
	            std::size_t size) {
		if (carrier_frequency >= 0.25f * 0.5f) {
			carrier_frequency = 0.25f * 0.5f;
		}
		if (formant_frequency >= 0.25f) {
			formant_frequency = 0.25f;
		}
		ParameterInterpolator carrier_frequency_modulation(&carrier_frequency_, carrier_frequency, size);
		ParameterInterpolator formant_frequency_modulation(&formant_frequency_, formant_frequency, size);
		ParameterInterpolator carrier_shape_modulation(&carrier_shape_, carrier_shape, size);
		ParameterInterpolator mode_modulation(&mode_, mode, size);

		float next_sample = next_sample_;
		while (size--) {
			float this_sample = next_sample;
			next_sample = 0.0f;
			const float f0 = carrier_frequency_modulation.Next();
			const float f1 = formant_frequency_modulation.Next();
			discontinuity_phase_ += 2.0f * f0;
			carrier_phase_ += f0;
			const bool reset = discontinuity_phase_ >= 1.0f;
			if (reset) {
				discontinuity_phase_ -= 1.0f;
				const float reset_time = discontinuity_phase_ / (2.0f * f0);
				const float carrier_phase_before = carrier_phase_ >= 1.0f ? 1.0f : 0.5f;
				const float carrier_phase_after = carrier_phase_ >= 1.0f ? 0.0f : 0.5f;
				const float before = Z(carrier_phase_before, 1.0f, formant_phase_ + (1.0f - reset_time) * f1,
				                       carrier_shape_modulation.subsample(1.0f - reset_time),
				                       mode_modulation.subsample(1.0f - reset_time));
				const float after = Z(carrier_phase_after, 0.0f, 0.0f, carrier_shape_modulation.subsample(1.0f),
				                      mode_modulation.subsample(1.0f));
				const float discontinuity = after - before;
				this_sample += discontinuity * ThisBlepSample(reset_time);
				next_sample += discontinuity * NextBlepSample(reset_time);
				formant_phase_ = reset_time * f1;
				if (carrier_phase_ > 1.0f) {
					carrier_phase_ = discontinuity_phase_ * 0.5f;
				}
			}
			else {
				formant_phase_ += f1;
				if (formant_phase_ >= 1.0f) {
					formant_phase_ -= 1.0f;
				}
			}
			if (carrier_phase_ >= 1.0f) {
				carrier_phase_ -= 1.0f;
			}
			next_sample += Z(carrier_phase_, discontinuity_phase_, formant_phase_, carrier_shape_modulation.Next(),
			                 mode_modulation.Next());
			*out++ = this_sample;
		}
		next_sample_ = next_sample;
	}

private:
	static float Z(float c, float d, float f, float shape, float mode) {
		float ramp_down = 0.5f * (1.0f + Sine(0.5f * d + 0.25f));
		float offset = 0.0f;
		float phase_shift = 0.0f;
		if (mode < 0.333f) {
			offset = 1.0f;
			phase_shift = 0.25f + mode * 1.50f;
		}
		else if (mode < 0.666f) {
			phase_shift = 0.7495f - (mode - 0.33f) * 0.75f;
			offset = -Sine(phase_shift);
		}
		else {
			phase_shift = 0.7495f - (mode - 0.33f) * 0.75f;
			offset = 0.001f;
		}
		const float discontinuity = Sine(f + phase_shift);
		float contour = 0.0f;
		if (shape < 0.5f) {
			shape *= 2.0f;
			if (c >= 0.5f) {
				ramp_down *= shape;
			}
			contour = 1.0f + (Sine(c + 0.25f) - 1.0f) * shape;
		}
		else {
			contour = Sine(c + shape * 0.5f);
		}
		return (ramp_down * (offset + discontinuity) - offset) * contour;
	}

	float carrier_phase_;
	float discontinuity_phase_;
	float formant_phase_;
	float next_sample_;
	float carrier_frequency_;
	float formant_frequency_;
	float carrier_shape_;
	float mode_;
};

// dsp/engine/waveshaping_engine.cc: the waveshaper's table morph and the two folders, one sample.
inline float Waveshape(float x, float shape) {
	static const int16_t* const tables[] = {
	    mi_macro_ref_tables::lut_ws_inverse_tan.data(), mi_macro_ref_tables::lut_ws_inverse_sin.data(),
	    mi_macro_ref_tables::lut_ws_linear.data(),      mi_macro_ref_tables::lut_ws_bump.data(),
	    mi_macro_ref_tables::lut_ws_double_bump.data(), mi_macro_ref_tables::lut_ws_double_bump.data()};
	shape = shape * 3.9999f;
	const auto shape_integral = static_cast<int32_t>(shape);
	const float shape_fractional = shape - static_cast<float>(shape_integral);
	const int16_t* shape_1 = tables[shape_integral];
	const int16_t* shape_2 = tables[shape_integral + 1];
	const float ws_index = 127.0f * x + 128.0f;
	auto ws_index_integral = static_cast<int32_t>(ws_index);
	const float ws_index_fractional = ws_index - static_cast<float>(ws_index_integral);
	ws_index_integral &= 255;
	const float x0 = static_cast<float>(shape_1[ws_index_integral]) / 32768.0f;
	const float x1 = static_cast<float>(shape_1[ws_index_integral + 1]) / 32768.0f;
	const float xx = x0 + (x1 - x0) * ws_index_fractional;
	const float y0 = static_cast<float>(shape_2[ws_index_integral]) / 32768.0f;
	const float y1 = static_cast<float>(shape_2[ws_index_integral + 1]) / 32768.0f;
	const float y = y0 + (y1 - y0) * ws_index_fractional;
	return xx + (y - xx) * shape_fractional;
}

inline float Fold(float index) {
	return InterpolateHermite(mi_macro_ref_tables::lut_fold.data() + 1, index, 512.0f);
}

inline float Fold2(float index) {
	return -InterpolateHermite(mi_macro_ref_tables::lut_fold_2.data() + 1, index, 512.0f);
}

// dsp/engine2/wave_terrain_engine.cc: the formula terrains 0-4 (copyright 2021).
inline float Squash(float x, float a) {
	x *= a;
	return x / (1.0f + std::fabs(x));
}

inline float Terrain(float x, float y, int terrain_index) {
	const float k = 4.0f;
	switch (terrain_index) {
	case 0:
		return (Squash(Sine(k + x * 1.273f), 2.0f) - Sine(k + y * (x + 1.571f) * 0.637f)) * 0.57f;
	case 1: {
		const float xy = x * y;
		return Sine(k + Sine(k + (x + y) * 0.637f) / (0.2f + xy * xy) * 0.159f);
	}
	case 2: {
		const float xy = x * y;
		return Sine(k + Sine(k + 2.387f * xy) / (0.350f + xy * xy) * 0.159f);
	}
	case 3: {
		const float xy = x * y;
		const float xys = (x - 0.25f) * (y + 0.25f);
		return Sine(k + xy / (2.0f + std::fabs(5.0f * xys)) * 6.366f);
	}
	case 4:
		return Sine(0.159f / (0.170f + std::fabs(y - 0.25f)) + 0.477f / (0.350f + std::fabs((x + 0.5f) * (y + 1.5f)))
		            + k);
	default:
		return 0.0f;
	}
}

// dsp/envelope.h
class LPGEnvelope {
public:
	void Init() {
		vactrol_state_ = 0.0f;
		gain_ = 1.0f;
		frequency_ = 0.5f;
		hf_bleed_ = 0.0f;
		ramp_up_ = false;
	}
	void Trigger() { ramp_up_ = true; }
	void ProcessPing(float attack, float short_decay, float decay_tail, float hf) {
		if (ramp_up_) {
			vactrol_state_ += attack;
			if (vactrol_state_ >= 1.0f) {
				vactrol_state_ = 1.0f;
				ramp_up_ = false;
			}
		}
		ProcessLP(ramp_up_ ? vactrol_state_ : 0.0f, short_decay, decay_tail, hf);
	}
	void ProcessLP(float level, float short_decay, float decay_tail, float hf) {
		const float vactrol_input = level;
		const float vactrol_error = (vactrol_input - vactrol_state_);
		const float vactrol_state_2 = vactrol_state_ * vactrol_state_;
		const float vactrol_state_4 = vactrol_state_2 * vactrol_state_2;
		const float tail = 1.0f - vactrol_state_;
		const float tail_2 = tail * tail;
		const float vactrol_coefficient =
		    (vactrol_error > 0.0f) ? 0.6f : short_decay + (1.0f - vactrol_state_4) * decay_tail;
		vactrol_state_ += vactrol_coefficient * vactrol_error;
		gain_ = vactrol_state_;
		frequency_ = 0.003f + 0.3f * vactrol_state_4 + hf * 0.04f;
		hf_bleed_ = (tail_2 + (1.0f - tail_2) * hf) * hf * hf;
	}
	float gain() const { return gain_; }
	float frequency() const { return frequency_; }
	float hf_bleed() const { return hf_bleed_; }

private:
	float vactrol_state_;
	float gain_;
	float frequency_;
	float hf_bleed_;
	bool ramp_up_;
};

// dsp/envelope.h
class DecayEnvelope {
public:
	void Init() { value_ = 0.0f; }
	void Trigger() { value_ = 1.0f; }
	void Process(float decay) { value_ *= (1.0f - decay); }
	float value() const { return value_; }

private:
	float value_;
};

// dsp/fx/low_pass_gate.h, with stmlib's Svf (filter.h) at FREQUENCY_DIRTY, low-pass.
class LowPassGate {
public:
	void Init() {
		previous_gain_ = 0.0f;
		state_1_ = 0.0f;
		state_2_ = 0.0f;
	}
	void Process(float gain, float frequency, float hf_bleed, float* in_out, std::size_t size) {
		ParameterInterpolator gain_modulation(&previous_gain_, gain, size);
		const float a = 3.736e-01f * kPi * kPi * kPi;
		const float g = frequency * (kPi + a * frequency * frequency);
		const float r = 1.0f / 0.4f;
		const float h = 1.0f / (1.0f + r * g + g * g);
		while (size--) {
			const float s = *in_out * gain_modulation.Next();
			const float hp = (s - r * state_1_ - g * state_1_ - state_2_) * h;
			const float bp = g * hp + state_1_;
			state_1_ = g * hp + bp;
			const float lp = g * bp + state_2_;
			state_2_ = g * bp + lp;
			*in_out++ = lp + (s - lp) * hf_bleed;
		}
	}
	void set_previous_gain(float gain) { previous_gain_ = gain; }

private:
	float previous_gain_;
	float state_1_;
	float state_2_;
};

// dsp/engine/swarm_engine.h: GrainEnvelope, its stmlib::Random::GetFloat() taken from @p random so a check can
// feed it the draws the kernel makes.
template <class Random>
class GrainEnvelope {
public:
	explicit GrainEnvelope(Random random) : random_{random} {}
	void Init() {
		from_ = 0.0f;
		interval_ = 1.0f;
		phase_ = 1.0f;
		fm_ = 0.0f;
		amplitude_ = 0.5f;
		previous_size_ratio_ = 0.0f;
		filter_coefficient_ = 0.0f;
	}
	void Step(float rate, bool burst_mode, bool start_burst) {
		bool randomize = false;
		if (start_burst) {
			phase_ = 0.5f;
			fm_ = 16.0f;
			randomize = true;
		}
		else {
			phase_ += rate * fm_;
			if (phase_ >= 1.0f) {
				phase_ -= static_cast<float>(static_cast<int>(phase_));
				randomize = true;
			}
		}
		if (randomize) {
			from_ += interval_;
			interval_ = random_() - from_;
			if (burst_mode) {
				fm_ *= 0.8f + 0.2f * random_();
			}
			else {
				fm_ = 0.5f + 1.5f * random_();
			}
		}
	}
	float frequency(float size_ratio) const {
		return size_ratio < 1.0f ? 2.0f * (from_ + interval_ * phase_) - 1.0f : from_;
	}
	float amplitude(float size_ratio) {
		float target_amplitude = 1.0f;
		if (size_ratio >= 1.0f) {
			float phase = (phase_ - 0.5f) * size_ratio;
			Constrain(phase, -1.0f, 1.0f);
			const float e = Sine(0.5f * phase + 1.25f);
			target_amplitude = 0.5f * (e + 1.0f);
		}
		if ((size_ratio >= 1.0f) ^ (previous_size_ratio_ >= 1.0f)) {
			filter_coefficient_ = 0.5f;
		}
		filter_coefficient_ *= 0.95f;
		previous_size_ratio_ = size_ratio;
		amplitude_ += (0.5f - filter_coefficient_) * (target_amplitude - amplitude_);
		return amplitude_;
	}
	float from() const { return from_; }

private:
	Random random_;
	float from_;
	float interval_;
	float phase_;
	float fm_;
	float amplitude_;
	float previous_size_ratio_;
	float filter_coefficient_;
};

// dsp/downsampler/4x_downsampler.h, its state held in the object.
class Downsampler {
public:
	void Accumulate(int i, float sample) {
		head_ += sample * mi_macro_ref_tables::lut_4x_downsampler_fir[3 - (i & 3)];
		tail_ += sample * mi_macro_ref_tables::lut_4x_downsampler_fir[i & 3];
	}
	float Read() {
		const float value = head_;
		head_ = tail_;
		tail_ = 0.0f;
		return value;
	}

private:
	float head_ = 0.0f;
	float tail_ = 0.0f;
};

// dsp/oscillator/oscillator.h

enum OscillatorShape {
	OSCILLATOR_SHAPE_IMPULSE_TRAIN,
	OSCILLATOR_SHAPE_SAW,
	OSCILLATOR_SHAPE_TRIANGLE,
	OSCILLATOR_SHAPE_SLOPE,
	OSCILLATOR_SHAPE_SQUARE,
};

inline constexpr float kMaxFrequency = 0.25f;
inline constexpr float kMinFrequency = 0.000001f;

class Oscillator {
public:
	void Init() {
		phase_ = 0.5f;
		next_sample_ = 0.0f;
		lp_state_ = 1.0f;
		hp_state_ = 0.0f;
		high_ = true;
		frequency_ = 0.001f;
		pw_ = 0.5f;
	}

	template <OscillatorShape shape>
	void Render(float frequency, float pw, float* out, std::size_t size) {
		Constrain(frequency, kMinFrequency, kMaxFrequency);
		Constrain(pw, std::fabs(frequency) * 2.0f, 1.0f - 2.0f * std::fabs(frequency));

		ParameterInterpolator fm(&frequency_, frequency, size);
		ParameterInterpolator pwm(&pw_, pw, size);

		float next_sample = next_sample_;

		while (size--) {
			float this_sample = next_sample;
			next_sample = 0.0f;

			const float frequency = fm.Next();
			const float pw = (shape == OSCILLATOR_SHAPE_TRIANGLE) ? 0.5f : pwm.Next();
			phase_ += frequency;

			if (shape <= OSCILLATOR_SHAPE_SAW) {
				if (phase_ >= 1.0f) {
					phase_ -= 1.0f;
					const float t = phase_ / frequency;
					this_sample -= ThisBlepSample(t);
					next_sample -= NextBlepSample(t);
				}
				next_sample += phase_;

				if (shape == OSCILLATOR_SHAPE_SAW) {
					*out++ = 2.0f * this_sample - 1.0f;
				}
				else {
					lp_state_ += 0.25f * ((hp_state_ - this_sample) - lp_state_);
					*out++ = 4.0f * lp_state_;
					hp_state_ = this_sample;
				}
			}
			else if (shape <= OSCILLATOR_SHAPE_SLOPE) {
				float slope_up = 2.0f;
				float slope_down = 2.0f;
				if (shape == OSCILLATOR_SHAPE_SLOPE) {
					slope_up = 1.0f / (pw);
					slope_down = 1.0f / (1.0f - pw);
				}
				if (high_ ^ (phase_ < pw)) {
					const float t = (phase_ - pw) / frequency;
					const float discontinuity = (slope_up + slope_down) * frequency;
					this_sample -= ThisIntegratedBlepSample(t) * discontinuity;
					next_sample -= NextIntegratedBlepSample(t) * discontinuity;
					high_ = phase_ < pw;
				}
				if (phase_ >= 1.0f) {
					phase_ -= 1.0f;
					const float t = phase_ / frequency;
					const float discontinuity = (slope_up + slope_down) * frequency;
					this_sample += ThisIntegratedBlepSample(t) * discontinuity;
					next_sample += NextIntegratedBlepSample(t) * discontinuity;
					high_ = true;
				}
				next_sample += high_ ? phase_ * slope_up : 1.0f - (phase_ - pw) * slope_down;
				*out++ = 2.0f * this_sample - 1.0f;
			}
			else {
				if (high_ ^ (phase_ >= pw)) {
					const float t = (phase_ - pw) / frequency;
					this_sample += ThisBlepSample(t);
					next_sample += NextBlepSample(t);
					high_ = phase_ >= pw;
				}
				if (phase_ >= 1.0f) {
					phase_ -= 1.0f;
					const float t = phase_ / frequency;
					this_sample -= ThisBlepSample(t);
					next_sample -= NextBlepSample(t);
					high_ = false;
				}
				next_sample += phase_ < pw ? 0.0f : 1.0f;
				*out++ = 2.0f * this_sample - 1.0f;
			}
		}
		next_sample_ = next_sample;
	}

private:
	float phase_;
	float next_sample_;
	float lp_state_;
	float hp_state_;
	bool high_;
	float frequency_;
	float pw_;
};

// dsp/oscillator/variable_shape_oscillator.h

class VariableShapeOscillator {
public:
	void Init() {
		master_phase_ = 0.0f;
		slave_phase_ = 0.0f;
		next_sample_ = 0.0f;
		previous_pw_ = 0.5f;
		high_ = false;
		master_frequency_ = 0.0f;
		slave_frequency_ = 0.01f;
		pw_ = 0.5f;
		waveshape_ = 0.0f;
		phase_modulation_ = 0.0f;
	}

	void Render(float frequency, float pw, float waveshape, float* out, std::size_t size) {
		Render<false, false>(0.0f, frequency, pw, waveshape, 0.0f, out, size);
	}

	void Render(float master_frequency, float frequency, float pw, float waveshape, float* out, std::size_t size) {
		Render<true, false>(master_frequency, frequency, pw, waveshape, 0.0f, out, size);
	}

	template <bool enable_sync, bool output_phase>
	void Render(float master_frequency, float frequency, float pw, float waveshape, float phase_modulation_amount,
	            float* out, std::size_t size) {
		if (master_frequency >= kMaxFrequency) {
			master_frequency = kMaxFrequency;
		}
		if (frequency >= kMaxFrequency) {
			frequency = kMaxFrequency;
		}
		if (frequency >= 0.25f) {
			pw = 0.5f;
		}
		else {
			Constrain(pw, frequency * 2.0f, 1.0f - 2.0f * frequency);
		}

		ParameterInterpolator master_fm(&master_frequency_, master_frequency, size);
		ParameterInterpolator fm(&slave_frequency_, frequency, size);
		ParameterInterpolator pwm(&pw_, pw, size);
		ParameterInterpolator waveshape_modulation(&waveshape_, waveshape, size);
		ParameterInterpolator phase_modulation(&phase_modulation_, phase_modulation_amount, size);

		float next_sample = next_sample_;

		while (size--) {
			bool reset = false;
			bool transition_during_reset = false;
			float reset_time = 0.0f;

			float this_sample = next_sample;
			next_sample = 0.0f;

			const float master_frequency = master_fm.Next();
			const float slave_frequency = fm.Next();
			const float pw = pwm.Next();
			const float waveshape = waveshape_modulation.Next();

			const float square_amount = std::max(waveshape - 0.5f, 0.0f) * 2.0f;
			const float triangle_amount = std::max(1.0f - waveshape * 2.0f, 0.0f);

			const float slope_up = 1.0f / (pw);
			const float slope_down = 1.0f / (1.0f - pw);

			if (enable_sync) {
				master_phase_ += master_frequency;
				if (master_phase_ >= 1.0f) {
					master_phase_ -= 1.0f;
					reset_time = master_phase_ / master_frequency;

					float slave_phase_at_reset = slave_phase_ + (1.0f - reset_time) * slave_frequency;
					reset = true;
					if (slave_phase_at_reset >= 1.0f) {
						slave_phase_at_reset -= 1.0f;
						transition_during_reset = true;
					}
					if (!high_ && slave_phase_at_reset >= pw) {
						transition_during_reset = true;
					}
					const float value = ComputeNaiveSample(slave_phase_at_reset, pw, slope_up, slope_down,
					                                       triangle_amount, square_amount);
					this_sample -= value * ThisBlepSample(reset_time);
					next_sample -= value * NextBlepSample(reset_time);
				}
			}
			else if (output_phase) {
				master_phase_ += master_frequency;
				if (master_phase_ >= 1.0f) {
					master_phase_ -= 1.0f;
				}
			}

			slave_phase_ += slave_frequency;
			while (transition_during_reset || !reset) {
				if (!high_) {
					if (slave_phase_ < pw) {
						break;
					}
					const float t = (slave_phase_ - pw) / (previous_pw_ - pw + slave_frequency);
					float triangle_step = (slope_up + slope_down) * slave_frequency;
					triangle_step *= triangle_amount;

					this_sample += square_amount * ThisBlepSample(t);
					next_sample += square_amount * NextBlepSample(t);
					this_sample -= triangle_step * ThisIntegratedBlepSample(t);
					next_sample -= triangle_step * NextIntegratedBlepSample(t);
					high_ = true;
				}

				if (high_) {
					if (slave_phase_ < 1.0f) {
						break;
					}
					slave_phase_ -= 1.0f;
					const float t = slave_phase_ / slave_frequency;
					float triangle_step = (slope_up + slope_down) * slave_frequency;
					triangle_step *= triangle_amount;

					this_sample -= (1.0f - triangle_amount) * ThisBlepSample(t);
					next_sample -= (1.0f - triangle_amount) * NextBlepSample(t);
					this_sample += triangle_step * ThisIntegratedBlepSample(t);
					next_sample += triangle_step * NextIntegratedBlepSample(t);
					high_ = false;
				}
			}

			if (enable_sync && reset) {
				slave_phase_ = reset_time * slave_frequency;
				high_ = false;
			}

			next_sample += ComputeNaiveSample(slave_phase_, pw, slope_up, slope_down, triangle_amount, square_amount);
			previous_pw_ = pw;

			if (output_phase) {
				float phasor = master_phase_;
				if (enable_sync) {
					const float w = 4.0f * (1.0f - master_phase_) * master_phase_;
					this_sample *= w * (2.0f - w);
					const float p2 = phasor * phasor;
					phasor += (p2 * p2 - phasor) * std::fabs(pw - 0.5f) * 2.0f;
				}
				*out++ = phasor + phase_modulation.Next() * this_sample;
			}
			else {
				*out++ = (2.0f * this_sample - 1.0f);
			}
		}

		next_sample_ = next_sample;
	}

	void set_master_phase(float master_phase) { master_phase_ = master_phase; }
	/// Test-only: the whole state, the interpolated parameters set to what the next Render targets (a flat ramp).
	void SetState(float master_phase, float slave_phase, float next_sample, float previous_pw, bool high,
	              float master_frequency, float slave_frequency, float pw, float waveshape, float phase_modulation) {
		master_phase_ = master_phase;
		slave_phase_ = slave_phase;
		next_sample_ = next_sample;
		previous_pw_ = previous_pw;
		high_ = high;
		master_frequency_ = master_frequency;
		slave_frequency_ = slave_frequency;
		pw_ = pw;
		waveshape_ = waveshape;
		phase_modulation_ = phase_modulation;
	}

private:
	float ComputeNaiveSample(float phase, float pw, float slope_up, float slope_down, float triangle_amount,
	                         float square_amount) const {
		float saw = phase;
		const float square = phase < pw ? 0.0f : 1.0f;
		const float triangle = phase < pw ? phase * slope_up : 1.0f - (phase - pw) * slope_down;
		saw += (square - saw) * square_amount;
		saw += (triangle - saw) * triangle_amount;
		return saw;
	}

	float master_phase_;
	float slave_phase_;
	float next_sample_;
	float previous_pw_;
	bool high_;
	float master_frequency_;
	float slave_frequency_;
	float pw_;
	float waveshape_;
	float phase_modulation_;
};

// dsp/oscillator/variable_saw_oscillator.h

inline constexpr float kVariableSawNotchDepth = 0.2f;

class VariableSawOscillator {
public:
	void Init() {
		phase_ = 0.0f;
		next_sample_ = 0.0f;
		previous_pw_ = 0.5f;
		high_ = false;
		frequency_ = 0.01f;
		pw_ = 0.5f;
		waveshape_ = 0.0f;
	}

	void Render(float frequency, float pw, float waveshape, float* out, std::size_t size) {
		if (frequency >= kMaxFrequency) {
			frequency = kMaxFrequency;
		}
		if (frequency >= 0.25f) {
			pw = 0.5f;
		}
		else {
			Constrain(pw, frequency * 2.0f, 1.0f - 2.0f * frequency);
		}

		ParameterInterpolator fm(&frequency_, frequency, size);
		ParameterInterpolator pwm(&pw_, pw, size);
		ParameterInterpolator waveshape_modulation(&waveshape_, waveshape, size);

		float next_sample = next_sample_;

		while (size--) {
			float this_sample = next_sample;
			next_sample = 0.0f;

			const float frequency = fm.Next();
			const float pw = pwm.Next();
			const float waveshape = waveshape_modulation.Next();
			const float triangle_amount = waveshape;
			const float notch_amount = 1.0f - waveshape;
			const float slope_up = 1.0f / (pw);
			const float slope_down = 1.0f / (1.0f - pw);

			phase_ += frequency;

			if (!high_ && phase_ >= pw) {
				const float triangle_step = (slope_up + slope_down) * frequency * triangle_amount;
				const float notch = (kVariableSawNotchDepth + 1.0f - pw) * notch_amount;
				const float t = (phase_ - pw) / (previous_pw_ - pw + frequency);
				this_sample += notch * ThisBlepSample(t);
				next_sample += notch * NextBlepSample(t);
				this_sample -= triangle_step * ThisIntegratedBlepSample(t);
				next_sample -= triangle_step * NextIntegratedBlepSample(t);
				high_ = true;
			}
			else if (phase_ >= 1.0f) {
				phase_ -= 1.0f;
				const float triangle_step = (slope_up + slope_down) * frequency * triangle_amount;
				const float notch = (kVariableSawNotchDepth + 1.0f) * notch_amount;
				const float t = phase_ / frequency;
				this_sample -= notch * ThisBlepSample(t);
				next_sample -= notch * NextBlepSample(t);
				this_sample += triangle_step * ThisIntegratedBlepSample(t);
				next_sample += triangle_step * NextIntegratedBlepSample(t);
				high_ = false;
			}

			next_sample += ComputeNaiveSample(phase_, pw, slope_up, slope_down, triangle_amount, notch_amount);
			previous_pw_ = pw;

			*out++ = (2.0f * this_sample - 1.0f) / (1.0f + kVariableSawNotchDepth);
		}

		next_sample_ = next_sample;
	}

	/// Test-only: the whole state, the interpolated parameters set to what the next Render targets (a flat ramp).
	void SetState(float phase, float next_sample, float previous_pw, bool high, float frequency, float pw,
	              float waveshape) {
		phase_ = phase;
		next_sample_ = next_sample;
		previous_pw_ = previous_pw;
		high_ = high;
		frequency_ = frequency;
		pw_ = pw;
		waveshape_ = waveshape;
	}

private:
	float ComputeNaiveSample(float phase, float pw, float slope_up, float slope_down, float triangle_amount,
	                         float notch_amount) const {
		const float notch_saw = phase < pw ? phase : 1.0f + kVariableSawNotchDepth;
		const float triangle = phase < pw ? phase * slope_up : 1.0f - (phase - pw) * slope_down;
		return notch_saw * notch_amount + triangle * triangle_amount;
	}

	float phase_;
	float next_sample_;
	float previous_pw_;
	bool high_;
	float frequency_;
	float pw_;
	float waveshape_;
};

} // namespace deluge::dsp::test::mi_macro_ref
// NOLINTEND
