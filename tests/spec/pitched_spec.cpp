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

/// Entry @p entry of waveform @p w, as render_periodic() puts it out
float value_of(size_t w, size_t entry) {
	return static_cast<float>(kWaveforms[w][waveform_index(static_cast<uint32_t>(entry))]) / 128.f;
}

/// @p n samples of waveform 0 at @p increment, cut into @p steps, from a note's start: read from @p offset in the
/// order @p multiplier gives, the table as it stands by default
std::vector<float> periodic(int32_t n, uint32_t increment, const Steps& steps, uint8_t offset = 0,
                            uint8_t multiplier = 1) {
	std::vector<float> out(static_cast<size_t>((n + 7) & ~7));
	PitchedState state{.phase = 0, .carry = 0.f, .random = 1u, .offset = offset, .multiplier = multiplier};
	render_periodic(n, increment, steps, kWaveforms[0], state, out.data());
	out.resize(static_cast<size_t>(n));
	return out;
}

} // namespace

describe pitched(
    "Pitched exciters: core", $ {
	    it(
	        "makes every set of steps zero-mean, at every offset", _ {
		        // A note reads its steps from any offset (PitchedState::offset): every 4 to 256 steps there, any start
		        for (size_t w = 0; w < 2; w++) {
			        for (size_t stride = 1; stride <= 64; stride *= 2) {
				        for (size_t offset = 0; offset < stride; offset++) {
					        int sum = 0;
					        const size_t count = 256 / stride;
					        for (size_t j = 0; j < count; j++) {
						        sum += kWaveforms[w][waveform_index(static_cast<uint32_t>(offset + (j * stride)))];
					        }
					        expect(sum).to_equal(0);
				        }
			        }
		        }
	        });

	    it(
	        "reads each of a waveform's values 8 times over", _ {
		        std::vector<int> reads(32);
		        for (uint32_t entry = 0; entry < 256; entry++) {
			        reads[waveform_index(entry)]++;
		        }
		        for (const int count : reads) {
			        expect(count).to_equal(8);
		        }
	        });

	    it(
	        "leaves no strong echo within a period", _ {
		        // How like itself each set of 64, 128 or 256 steps is, any distance along it: 1 is a copy. A strong one
		        // would be heard as a comb filter. (A quarter period apart is left out: adding up to 0 makes those
		        // alike)
		        for (size_t w = 0; w < 2; w++) {
			        for (size_t stride = 1; stride <= 4; stride *= 2) {
				        const size_t count = 256 / stride;
				        for (size_t offset = 0; offset < stride; offset++) {
					        const auto likeness = [&](size_t distance) {
						        double sum = 0.;
						        for (size_t j = 0; j < count; j++) {
							        sum += static_cast<double>(value_of(w, offset + (j * stride)))
							               * static_cast<double>(
							                   value_of(w, offset + (((j + distance) % count) * stride)));
						        }
						        return sum;
					        };
					        const double itself = likeness(0);
					        for (size_t distance = 1; distance < count / 2; distance++) {
						        if (distance % (count / 4) != 0) {
							        expect(std::abs(likeness(distance) / itself)).to_be_less_than(0.3);
						        }
					        }
				        }
			        }
		        }
	        });

	    it(
	        "makes the two waveforms as loud as each other", _ {
		        double squares[2] = {};
		        for (size_t w = 0; w < 2; w++) {
			        for (size_t i = 0; i < 256; i++) {
				        squares[w] += static_cast<double>(value_of(w, i)) * static_cast<double>(value_of(w, i));
			        }
		        }
		        expect(std::abs(10. * std::log10(squares[0] / squares[1]))).to_be_less_than(0.1);
	        });

	    it(
	        "gives the two sources different waveforms", _ {
		        double ab = 0., aa = 0., bb = 0.;
		        for (size_t i = 0; i < 256; i++) {
			        const double a = static_cast<double>(value_of(0, i));
			        const double b = static_cast<double>(value_of(1, i));
			        ab += a * b;
			        aa += a * a;
			        bb += b * b;
		        }
		        expect(std::abs(ab / std::sqrt(aa * bb))).to_be_less_than(0.2);
	        });

	    it(
	        "holds the most steps to about a period's samples, smoothly with the pitch", _ {
		        // Within 0.09 of log2 of the period's samples, the straight line through each octave's error at most
		        for (const double hz : {200., 220., 300., 440., 1000., 5000., 10000.}) {
			        const double exact = std::clamp(std::log2(44100. / hz), 2., 8.);
			        expect(static_cast<double>(most_steps_log2(increment_of(hz))))
			            .to_be_between(exact - 0.09, exact + 0.09);
		        }
		        expect(most_steps_log2(increment_of(20.))).to_equal(8.f);
		        expect(most_steps_log2(increment_of(15000.))).to_equal(2.f);
		        // No jump anywhere from 100 Hz to 15 kHz, octave edges included
		        float last = most_steps_log2(increment_of(100.));
		        for (double hz = 100.; hz < 15000.; hz *= 1.001) {
			        const float now = most_steps_log2(increment_of(hz));
			        expect(static_cast<double>(last - now)).to_be_between(-1e-6, 0.002);
			        last = now;
		        }
	        });

	    it(
	        "spreads u over each note's own range of steps", _ {
		        // b = 2 + u·(most − 2): 4 steps at u = 0, the most the note can use at u = 1, every note. Coarse is b
		        // rounded down, fine one more (to at most 8), and the blend b's fraction
		        const auto check = [&](float u, double hz, float held_u) {
			        const uint32_t increment = increment_of(hz);
			        const float b = 2.f + (held_u * (most_steps_log2(increment) - 2.f));
			        const Steps steps = steps_for(u, increment);
			        expect(static_cast<double>(steps.log2)).to_be_between(b - 1e-6, b + 1e-6);
			        expect(steps.coarse).to_equal(static_cast<uint32_t>(b));
			        expect(steps.fine).to_equal(std::min(static_cast<uint32_t>(b) + 1u, 8u));
			        expect(static_cast<double>(steps.blend))
			            .to_be_between(b - std::floor(b) - 1e-6, b - std::floor(b) + 1e-6);
		        };
		        for (const double hz : {110., 220., 1760., 15000.}) {
			        for (const float u : {0.f, 0.25f, 0.5f, 1.f}) {
				        check(u, hz, u);
			        }
		        }
		        expect(steps_for(0.f, increment_of(220.)).log2).to_equal(2.f);
		        expect(steps_for(1.f, increment_of(110.)).log2).to_equal(8.f);
		        // A note too high for more than 4 steps has only those
		        expect(steps_for(1.f, increment_of(15000.)).log2).to_equal(2.f);
		        // Out of range, and a NaN, held to the ends
		        check(-1.f, 220., 0.f);
		        check(2.f, 220., 1.f);
		        check(std::numeric_limits<float>::quiet_NaN(), 220., 0.f);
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
		        // To the rounding of its 16-bit sums
		        expect(off_half).to_be_less_than(3. / 16384.);
		        expect(apart).to_be_greater_than(0.1);
	        });

	    it(
	        "crossfades a sample exactly in the middle of a step", _ {
		        // 2^26: 64 samples a period, so with 4 steps sample 8 is the middle of the first. Half way to 8 steps
		        // it's half way from the line between the two steps to the value of the fine one there
		        const std::vector<float> out =
		            periodic(64, 1u << 26, {.log2 = 2.5f, .coarse = 2, .fine = 3, .blend = 0.5f});
		        for (size_t step = 0; step < 4; step++) {
			        const float line = 0.5f * (value_of(0, 64 * step) + value_of(0, (64 * (step + 1)) & 255));
			        const float expected = 0.5f * (line + value_of(0, (64 * step) + 32));
			        expect(static_cast<double>(std::abs(out[(16 * step) + 8] - expected))).to_be_less_than(3. / 16384.);
		        }
	        });

	    it(
	        "drops every other step for the coarser count", _ {
		        // 2^26: 64 samples a period. At 8 steps each lasts 8 samples, at 4 steps 16, so the coarse waveform's
		        // step starts are every other one of the fine's
		        const std::vector<float> fine = periodic(64, 1u << 26, {.log2 = 3.f, .coarse = 3, .fine = 3});
		        const std::vector<float> coarse = periodic(64, 1u << 26, {.log2 = 2.f, .coarse = 2, .fine = 2});
		        for (size_t step = 0; step < 4; step++) {
			        expect(coarse[16 * step]).to_equal(fine[16 * step]);
			        expect(coarse[16 * step]).to_equal(value_of(0, 64 * step));
		        }
	        });

	    it(
	        "reads the steps a note's offset and multiplier pick, coarse ones still every other fine one", _ {
		        // As above, with step j at entry (multiplier·j·stride + offset) mod 256
		        constexpr uint8_t kOffset = 37;
		        constexpr uint8_t kMultiplier = 53;
		        const std::vector<float> fine =
		            periodic(64, 1u << 26, {.log2 = 3.f, .coarse = 3, .fine = 3}, kOffset, kMultiplier);
		        const std::vector<float> coarse =
		            periodic(64, 1u << 26, {.log2 = 2.f, .coarse = 2, .fine = 2}, kOffset, kMultiplier);
		        for (size_t step = 0; step < 4; step++) {
			        expect(coarse[16 * step]).to_equal(fine[16 * step]);
			        expect(coarse[16 * step]).to_equal(value_of(0, ((kMultiplier * step * 64) + kOffset) & 255));
		        }
		        for (size_t step = 0; step < 8; step++) {
			        expect(fine[8 * step]).to_equal(value_of(0, ((kMultiplier * step * 32) + kOffset) & 255));
		        }
	        });

	    it(
	        "draws a note's offset and an odd multiplier at its start", _ {
		        PitchedState state{.phase = 123, .carry = 0.f, .random = 1u, .offset = 0, .multiplier = 1};
		        std::vector<uint32_t> offsets;
		        std::vector<uint32_t> multipliers;
		        for (int note = 0; note < 256; note++) {
			        state.reset();
			        expect(state.phase).to_equal(0u);
			        expect(static_cast<uint32_t>(state.offset)).to_be_less_than(64u);
			        expect(state.multiplier & 1u).to_equal(1u);
			        offsets.push_back(state.offset);
			        multipliers.push_back(state.multiplier);
		        }
		        std::ranges::sort(offsets);
		        std::ranges::sort(multipliers);
		        // Spread over their ranges: most of the 64 offsets and 128 multipliers come up in 256 notes
		        expect(static_cast<double>(std::ranges::unique(offsets).begin() - offsets.begin()))
		            .to_be_greater_than(48.);
		        expect(static_cast<double>(std::ranges::unique(multipliers).begin() - multipliers.begin()))
		            .to_be_greater_than(80.);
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
