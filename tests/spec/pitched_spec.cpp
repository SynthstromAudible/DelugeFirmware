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
/// @brief The pitched exciters' core (src/dsp/fixed/osc/pitched.h): the fixed waveform table, the step counts that
/// keep a high note's steps no faster than the sample rate, the crossfade between them, and the pulse train's flips.

#include "cppspec.hpp"
#include "dsp/fixed/osc/pitched.h"
#include <algorithm>
#include <cmath>
#include <limits>
#include <vector>

namespace {

using namespace deluge::dsp::fixed::pitched;

/// The inverse of 69069 modulo 2^32, so a test can pick the state a draw will land on
constexpr uint32_t inverse_of_multiplier() {
	uint32_t inverse = 69069u;
	for (int i = 0; i < 5; i++) {
		inverse *= 2u - 69069u * inverse;
	}
	return inverse;
}

uint32_t increment_of(double hz) {
	return static_cast<uint32_t>(std::lround(hz / 44100. * 4294967296.));
}

/// @p n samples of waveform 0 at @p increment, cut into @p steps, from a note's start
std::vector<float> periodic(int32_t n, uint32_t increment, const Steps& steps) {
	std::vector<float> out(static_cast<size_t>((n + 7) & ~7));
	PitchedState state{.phase = 0, .carry = 0.f, .random = 1u};
	render_periodic(n, increment, steps, kWaveforms[0], state, out.data());
	out.resize(static_cast<size_t>(n));
	return out;
}

} // namespace

describe pitched(
    "Pitched exciters: core", $ {
	    it(
	        "makes every stride of each waveform zero-mean", _ {
		        for (size_t w = 0; w < 2; w++) {
			        for (size_t stride = 1; stride <= 64; stride *= 2) {
				        double sum = 0.;
				        const size_t count = 256 / stride;
				        for (size_t j = 0; j < count; j++) {
					        sum += static_cast<double>(kWaveforms[w][j * stride]);
				        }
				        expect(std::abs(sum / static_cast<double>(count))).to_be_less_than(1e-6);
			        }
		        }
	        });

	    it(
	        "scales each waveform to a peak of 1", _ {
		        for (size_t w = 0; w < 2; w++) {
			        float peak = 0.f;
			        for (const float v : kWaveforms[w]) {
				        peak = std::max(peak, std::abs(v));
			        }
			        expect(peak).to_equal(1.f);
		        }
	        });

	    it(
	        "gives the two sources different waveforms", _ {
		        double ab = 0., aa = 0., bb = 0.;
		        for (size_t i = 0; i < 256; i++) {
			        const double a = static_cast<double>(kWaveforms[0][i]);
			        const double b = static_cast<double>(kWaveforms[1][i]);
			        ab += a * b;
			        aa += a * a;
			        bb += b * b;
		        }
		        expect(std::abs(ab / std::sqrt(aa * bb))).to_be_less_than(0.2);
	        });

	    it(
	        "pins the waveforms", _ {
		        constexpr float expected[2][4] = {{0.73867768f, -0.276297033f, 0.631442308f, -0.216541186f},
		                                          {-0.77637285f, -0.893487632f, 0.106554791f, -0.675884664f}};
		        for (size_t w = 0; w < 2; w++) {
			        for (size_t i = 0; i < 4; i++) {
				        expect(static_cast<double>(kWaveforms[w][i]))
				            .to_be_between(expected[w][i] - 1e-7, expected[w][i] + 1e-7);
			        }
		        }
	        });

	    it(
	        "never steps faster than the sample rate", _ {
		        expect(max_steps_log2(increment_of(20.))).to_equal(8u);
		        expect(max_steps_log2(increment_of(110.))).to_equal(8u);
		        expect(max_steps_log2(increment_of(220.))).to_equal(7u);
		        expect(max_steps_log2(increment_of(440.))).to_equal(6u);
		        expect(max_steps_log2(increment_of(5000.))).to_equal(3u);
		        expect(max_steps_log2(increment_of(15000.))).to_equal(2u);
	        });

	    it(
	        "spreads u over each note's own range of steps", _ {
		        const auto check = [&](float u, double hz, float log2, uint32_t coarse, uint32_t fine, float blend) {
			        const Steps steps = steps_for(u, increment_of(hz));
			        expect(steps.log2).to_equal(log2);
			        expect(steps.coarse).to_equal(coarse);
			        expect(steps.fine).to_equal(fine);
			        expect(steps.blend).to_equal(blend);
		        };
		        // 4 steps at u = 0, the most the note can use at u = 1, every note
		        check(0.f, 220., 2.f, 2u, 3u, 0.f);
		        check(0.5f, 220., 4.5f, 4u, 5u, 0.5f);
		        check(1.f, 220., 7.f, 7u, 7u, 0.f);
		        check(1.f, 110., 8.f, 8u, 8u, 0.f);
		        check(1.f, 1760., 4.f, 4u, 4u, 0.f);
		        check(0.5f, 1760., 3.f, 3u, 4u, 0.f);
		        // A note too high for more than 4 steps has only those
		        check(1.f, 15000., 2.f, 2u, 2u, 0.f);
		        // Out of range, and a NaN, held to the ends
		        check(-1.f, 220., 2.f, 2u, 3u, 0.f);
		        check(2.f, 220., 7.f, 7u, 7u, 0.f);
		        check(std::numeric_limits<float>::quiet_NaN(), 220., 2.f, 2u, 3u, 0.f);
	        });

	    it(
	        "crossfades from the coarse step count to the fine one", _ {
		        const uint32_t increment = increment_of(110.);
		        const std::vector<float> coarse = periodic(1000, increment, {.log2 = 4.f, .coarse = 4, .fine = 4});
		        const std::vector<float> fine = periodic(1000, increment, {.log2 = 5.f, .coarse = 5, .fine = 5});
		        const std::vector<float> none =
		            periodic(1000, increment, {.log2 = 4.f, .coarse = 4, .fine = 5, .blend = 0.f});
		        const std::vector<float> half =
		            periodic(1000, increment, {.log2 = 4.5f, .coarse = 4, .fine = 5, .blend = 0.5f});
		        double off_none = 0.;
		        double off_half = 0.;
		        double apart = 0.;
		        for (size_t i = 0; i < coarse.size(); i++) {
			        off_none = std::max(off_none, std::abs(static_cast<double>(none[i] - coarse[i])));
			        const double between = 0.5 * (static_cast<double>(coarse[i]) + static_cast<double>(fine[i]));
			        off_half = std::max(off_half, std::abs(static_cast<double>(half[i]) - between));
			        apart = std::max(apart, std::abs(static_cast<double>(fine[i] - coarse[i])));
		        }
		        expect(off_none).to_equal(0.);
		        expect(off_half).to_be_less_than(1e-6);
		        expect(apart).to_be_greater_than(0.1);
	        });

	    it(
	        "drops every other step for the coarser count", _ {
		        // 2^26: 64 samples a period. At 8 steps each lasts 8 samples, at 4 steps 16, so the coarse waveform's
		        // step starts are every other one of the fine's
		        const std::vector<float> fine = periodic(64, 1u << 26, {.log2 = 3.f, .coarse = 3, .fine = 3});
		        const std::vector<float> coarse = periodic(64, 1u << 26, {.log2 = 2.f, .coarse = 2, .fine = 2});
		        for (size_t step = 0; step < 4; step++) {
			        expect(coarse[16 * step]).to_equal(fine[16 * step]);
			        expect(coarse[16 * step]).to_equal(kWaveforms[0][64 * step]);
		        }
	        });

	    it(
	        "flips a pulse's sign with the chance asked", _ {
		        // 2^26: a pulse every 64 samples, each all in one sample
		        constexpr int32_t kPulses = 4000;
		        constexpr int32_t kSamples = 64 * kPulses;
		        for (const float flip : {0.f, 0.25f, 0.5f}) {
			        std::vector<float> out(kSamples + 8);
			        PitchedState state{.phase = 0, .carry = 0.f, .random = 12345u};
			        render_pulses(kSamples, 1u << 26, flip, state, out.data());
			        int flipped = 0;
			        double sum = 0.;
			        for (int32_t i = 0; i < kSamples; i++) {
				        sum += static_cast<double>(out[i]);
				        if (i % 64 == 0) {
					        flipped += out[i] < 0.f ? 1 : 0;
				        }
			        }
			        const double chance = static_cast<double>(flipped) / kPulses;
			        expect(chance).to_be_between(static_cast<double>(flip) - 0.03, static_cast<double>(flip) + 0.03);
			        // Its mean, 1 − 2·flip a pulse, taken off: what's left is the flips' luck
			        const double expected = (1. - (2. * static_cast<double>(flip))) * kPulses;
			        const double luck = (kPulses - (2. * flipped)) - expected;
			        expect(std::abs(sum - luck)).to_be_less_than(0.01 * kPulses);
		        }
	        });

	    it(
	        "puts no flips in a plain pulse train", _ {
		        std::vector<float> out(4096 + 8);
		        PitchedState state{.phase = 0, .carry = 0.f, .random = 777u};
		        render_pulses(4096, increment_of(441.), 0.f, state, out.data());
		        const auto lowest = *std::min_element(out.begin(), out.begin() + 4096);
		        // Only the mean taken off goes below 0: 1/100 a sample at 441 Hz
		        expect(static_cast<double>(lowest)).to_be_greater_than(-0.011);
	        });

	    it(
	        "hashes the way lowbias32 does", _ {
		        expect(lowbias32(0u)).to_equal(0x0u);
		        expect(lowbias32(1u)).to_equal(0x688990c0u);
		        expect(lowbias32(0xdeadbeefu)).to_equal(0xe628c683u);
	        });

	    it(
	        "draws from the generator's top 24 bits", _ {
		        static_assert(inverse_of_multiplier() * 69069u == 1u);
		        PitchedState state{};
		        state.random = 0x7fffffffu * inverse_of_multiplier();
		        expect(next_signed24(state)).to_equal((1 << 23) - 1);
		        state.random = 0x80000000u * inverse_of_multiplier();
		        expect(next_signed24(state)).to_equal(-(1 << 23));
	        });
    });

CPPSPEC_SPEC(pitched)
