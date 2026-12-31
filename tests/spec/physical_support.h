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

/// @file
/// @brief What the physical engine's specs share: a source set up to render, the constants they render at, and how
/// they measure what comes out.

#pragma once

#include "dsp/fixed/osc/physical/modal.h"
#include "dsp/fixed/osc/physical/part.h"
#include "dsp/fixed/osc/physical/string.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <span>
#include <vector>

namespace engine = deluge::dsp::fixed::physical;
using engine::Exciter;
using engine::Resonator;

namespace physical_spec_support {

inline constexpr double kSampleRate = 44100.;
inline constexpr double kTau = 6.283185307179586;
/// About the gain a source gets at the default osc volume (Q31 units: 1/32 of full scale), as the emulator measured
inline constexpr float kTypicalGain = 0x1p26f;
/// A gain quiet enough that a string isn't pulled sharp (common.h's kStretchFloor: under a cent's left at pitch),
/// for what's about a string at rest: its tuning, its tone, its being linear
inline constexpr float kQuietGain = 0x1p22f;

/// A resonator's output at full level, all through a block (common.h's OutputLevel)
inline constexpr engine::OutputLevel kFullLevel{.start = 1.f, .step = 0.f};

/// The phase increment of @p hz
inline uint32_t increment_of(double hz) {
	return static_cast<uint32_t>(std::lround(hz / kSampleRate * 4294967296.));
}

/// A source's setup with everything filled in
struct Voice {
	engine::SourceState state = engine::SourceState::starting(1);
	std::vector<float> line = std::vector<float>(engine::kStringStorage, 0.f);
	engine::SourceSetup setup{};

	Voice(Exciter exciter, Resonator resonator, double hz, float damping, float shape, float timbre = 0.f,
	      float colour = 0.f) {
		state.retrigger();
		setup = {
		    .exciter = exciter,
		    .exciter_on = true,
		    .resonator = resonator,
		    .increment = increment_of(hz),
		    .exciter_params = {.timbre = timbre, .colour = colour, .shape = 0.f},
		    .ratio = 1.f,
		    .resonator_params = {.timbre = 0.f, .colour = damping, .shape = shape},
		    .level = 1.f,
		    .gain = {0x1p30f, 0x1p30f}, // half scale
		    .state = &state,
		    .line = line.data() + engine::kStringFront,
		};
	}

	/// A copy, ringing on from where @p other is
	Voice(const Voice& other) : state{other.state}, line{other.line}, setup{other.setup} {
		setup.state = &state;
		setup.line = line.data() + engine::kStringFront;
	}
	Voice& operator=(const Voice&) = delete;

	/// @p samples more, in blocks of @p block (gain set to @p gain for them), as floats at full scale 1
	template <class BeforeBlock>
	std::vector<double> render(int samples, int block, float gain, bool forceRecompute, BeforeBlock&& beforeBlock) {
		setup.gain = {gain, gain};
		engine::Scratch scratch{};
		std::vector<double> out;
		alignas(16) std::array<int32_t, engine::kMaxBlock> buffer{};
		for (int done = 0; done < samples; done += block) {
			const int n = std::min(block, samples - done);
			beforeBlock(*this, done);
			if (forceRecompute) {
				if (state.coefficients.kind == engine::CoefficientCache::Kind::STRING) {
					// Recomputed, but still glided from (part.cpp's plan_glide())
					state.coefficients.payload.string.period_input = -1.f;
				}
				else {
					state.coefficients.kind = engine::CoefficientCache::Kind::NONE;
				}
			}
			engine::render_part({&setup, nullptr}, engine::Routing::PAIRS,
			                    std::span{reinterpret_cast<deluge::dsp::q31*>(buffer.data()), static_cast<size_t>(n)},
			                    engine::Output::REPLACE, scratch);
			for (int i = 0; i < n; i++) {
				out.push_back(buffer[i] * 0x1p-31);
			}
		}
		return out;
	}

	/// As if what's coming in at @p gain had gone on a while (InputTrack), so it neither bends the resonator nor
	/// stiffens a string
	Voice& bowed_at(float gain) {
		const float level = gain * 0x1p-31f;
		state.resonator.input = {.level = level, .most = level, .fresh = 0.f};
		return *this;
	}

	std::vector<double> render(int samples, int block = 128, float gain = 0x1p30f, bool forceRecompute = false) {
		return render(samples, block, gain, forceRecompute, [](Voice&, int) {});
	}
};

inline double rms(std::span<const double> x) {
	double sum = 0;
	for (double v : x) {
		sum += v * v;
	}
	return std::sqrt(sum / static_cast<double>(x.size()));
}

inline double peak(std::span<const double> x) {
	double p = 0;
	for (double v : x) {
		p = std::max(p, std::abs(v));
	}
	return p;
}

/// The level of @p x at @p hz (a Goertzel filter: the DFT at one frequency)
inline double level_at(std::span<const double> x, double hz) {
	const double w = kTau * hz / kSampleRate;
	double re = 0;
	double im = 0;
	for (size_t i = 0; i < x.size(); i++) {
		re += x[i] * std::cos(w * static_cast<double>(i));
		im += x[i] * std::sin(w * static_cast<double>(i));
	}
	return std::hypot(re, im) * 2. / static_cast<double>(x.size());
}

/// The time, in seconds, @p x takes to fall 60 dB, from its RMS in two windows @p from and @p to seconds in
inline double t60(std::span<const double> x, double from, double to) {
	constexpr int kWindow = 2048;
	const auto at = [&](double seconds) {
		const auto start = static_cast<size_t>(seconds * kSampleRate);
		return rms(x.subspan(start, kWindow));
	};
	const double db = 20. * std::log10(at(from) / at(to));
	return 60. * (to - from) / db;
}

/// The T60 a resonator's fundamental is tuned to at @p damping, in seconds (decay_rate(), log2(1000) per T60), so
/// these follow it as it's retuned
inline double expected_t60(float damping) {
	return 9.96578428 / static_cast<double>(engine::decay_rate(damping)) / kSampleRate;
}

/// Eight modes' values, from the two vectors of four they're worked out in
inline std::array<float, 8> unpack(const std::array<Argon<float>, 2>& v) {
	std::array<float, 8> out{};
	Argon<float> low = v[0];
	Argon<float> high = v[1];
	low.StoreTo(&out[0]);
	high.StoreTo(&out[4]);
	return out;
}

/// The @p combo-th (0 to 485) of the combinations of each bend at its low end, its identity or its high end, with the
/// radiation at 0 or at its high end (the combinations from 243 up)
inline engine::ModeBends bends_of_combo(int32_t combo) {
	namespace mi = engine::modal_internal;
	const std::array<mi::BendRange, 5> ranges{mi::kPowerRange, mi::kStiffnessRange, mi::kStretchRange,
	                                          mi::kLoadingRange, mi::kWarpRange};
	const std::array<float, 5> identity{1.f, 0.f, 1.f, 0.f, 0.f};
	std::array<float, 5> v{};
	int32_t rest = combo;
	for (size_t i = 0; i < 5; i++) {
		const int32_t pick = rest % 3;
		rest /= 3;
		v[i] = pick == 0 ? ranges[i].low : (pick == 1 ? identity[i] : ranges[i].high);
	}
	return {.power = v[0],
	        .stiffness = v[1],
	        .stretch = v[2],
	        .loading = v[3],
	        .warp = v[4],
	        .radiation = rest % 2 == 0 ? 0.f : mi::kRadiationRange.high};
}

} // namespace physical_spec_support
