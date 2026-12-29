/*
 * Copyright © 2026 Mark Adams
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
#include "dsp/sample_reading.h"

#include "cppspec.hpp"

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <random>
#include <vector>

// Reading sample data several values at a time (dsp/sample_reading.h), checked against reading them one by one: every
// format, forwards and backwards, for lengths that do and don't come out at a multiple of four.

namespace {

namespace reading = deluge::dsp::sample_reading;

constexpr int32_t kFrames = 1200;
constexpr int32_t kMargin = 64;
/// Out of a full scale of 1 << 31
constexpr int64_t kRoundingAllowed = 4;

/// Random sample data, with a way to read single values out of it
template <int32_t byteDepth, int32_t channels>
struct Data {
	std::vector<uint8_t> bytes = std::vector<uint8_t>(kFrames * byteDepth * channels + 2 * kMargin);

	Data() {
		std::mt19937 random{1};
		std::ranges::generate(bytes, [&] { return static_cast<uint8_t>(random()); });
	}
	/// Where a play position would point for this frame
	char* position(int32_t frame) {
		return reinterpret_cast<char*>(&bytes[kMargin + frame * byteDepth * channels - (4 - byteDepth)]);
	}
	int32_t value(int32_t frame, int32_t channel) const {
		uint32_t value = 0;
		for (int32_t i = 0; i < byteDepth; i++) {
			value |= static_cast<uint32_t>(bytes[kMargin + (frame * channels + channel) * byteDepth + i])
			         << (8 * (4 - byteDepth + i));
		}
		return static_cast<int32_t>(value);
	}
};

int32_t atLevel(int32_t value, int32_t level) {
	return static_cast<int32_t>((static_cast<int64_t>(value) * level) >> 32);
}

/// The furthest that readNative() gets from adding the values one by one
template <int32_t byteDepth, int32_t channels, int32_t channelsOut, bool reversed>
int64_t nativeError() {
	Data<byteDepth, channels> data;
	int64_t worst = 0;
	for (int32_t frames : {1, 2, 3, 4, 5, 7, 8, 64, 127}) {
		constexpr int32_t kLevel = 1 << 29;
		constexpr int32_t kIncrement = -(1 << 20);
		const int32_t start = reversed ? 500 : 10;
		std::vector<int32_t> out(frames * channelsOut + 1, 1000);
		char* end = reading::readNative<byteDepth, channels, channelsOut, reversed>(data.position(start), out.data(),
		                                                                            frames, kLevel, kIncrement);
		if (end != data.position(reversed ? start - frames : start + frames) || out.back() != 1000) {
			return INT32_MAX; // Went on from the wrong place, or wrote past the end
		}
		for (int32_t i = 0; i < frames; i++) {
			const int32_t frame = reversed ? start - i : start + i;
			for (int32_t channel = 0; channel < channelsOut; channel++) {
				int32_t value = data.value(frame, channel);
				if (channels > channelsOut) {
					value = (value >> 1) + (data.value(frame, 1) >> 1);
				}
				const int64_t expected = 1000 + atLevel(value, kLevel + (i + 1) * kIncrement);
				worst = std::max(worst, std::abs(out[i * channelsOut + channel] - expected));
			}
		}
	}
	return worst;
}

template <int32_t byteDepth>
int64_t nativeErrorOfAll() {
	return std::max({nativeError<byteDepth, 1, 1, false>(), nativeError<byteDepth, 1, 1, true>(),
	                 nativeError<byteDepth, 2, 1, false>(), nativeError<byteDepth, 2, 1, true>(),
	                 nativeError<byteDepth, 2, 2, false>(), nativeError<byteDepth, 2, 2, true>()});
}

/// The furthest that readSinc() gets from applying the kernels one tap at a time, over a few calls following on from
/// each other
template <int32_t byteDepth, int32_t channels, bool reversed>
int64_t sincError(uint32_t phaseIncrement) {
	constexpr int32_t kKernel = 2;
	constexpr int32_t kStart = reversed ? kFrames - 20 : 20;
	const auto frameAt = [](int32_t i) { return reversed ? kStart - i : kStart + i; };
	Data<byteDepth, channels> data;
	deluge::dsp::Interpolator interpolator;
	reading::ResampleState state{.pos = data.position(kStart), .phase = 0x123456};
	uint64_t phase = state.phase; // From the start, so the whole part is how many frames have been read
	int64_t worst = 0;
	bool jumpFirst = false;

	for (int32_t wanted : {5, 64, 1, 128, 30}) {
		while (wanted > 0) {
			std::vector<int32_t> results(wanted * channels + 1, 1000);
			const int32_t done = reading::readSinc<byteDepth, channels, reversed>(
			    state, interpolator, results.data(), wanted, phaseIncrement, jumpFirst, kKernel);
			if (done <= 0 || done > wanted || results.back() != 1000) {
				return INT32_MAX;
			}
			for (int32_t i = 0; i < done; i++) {
				phase += (i > 0 || jumpFirst) ? phaseIncrement : 0;
				const int32_t newest = static_cast<int32_t>(phase >> 24) - 1;
				const auto* kernel = windowedSincKernel[kKernel][(phase >> 20) & 15];
				const auto* nextKernel = windowedSincKernel[kKernel][((phase >> 20) & 15) + 1];
				const auto strength = static_cast<int32_t>((phase >> 5) & 0x7FFF);
				for (int32_t channel = 0; channel < channels; channel++) {
					int64_t expected = 0;
					for (int32_t tap = 0; tap < kInterpolationMaxNumSamples; tap++) {
						if (newest - tap < 0) {
							break; // Nothing had been read before the start
						}
						const int32_t weight = kernel[tap] + (((nextKernel[tap] - kernel[tap]) * 2 * strength) >> 16);
						expected += weight * (data.value(frameAt(newest - tap), channel) >> 16);
					}
					const int32_t got = results[i * channels + channel];
					// It may wrap, given noise at full scale, but the same way
					worst =
					    std::max<int64_t>(worst, std::abs(static_cast<int64_t>(got) - static_cast<int32_t>(expected)));
				}
			}
			jumpFirst = true;
			wanted -= done;
		}
	}
	if (state.pos != data.position(frameAt(static_cast<int32_t>(phase >> 24)))) {
		return INT32_MAX;
	}
	return worst;
}

template <int32_t byteDepth>
int64_t sincErrorOfAll() {
	int64_t worst = 0;
	for (uint32_t phaseIncrement : {1U << 22, (1U << 24) - 1, (1U << 24) + 12345, 3U << 24, 80000000U}) {
		worst = std::max({worst, sincError<byteDepth, 1, false>(phaseIncrement),
		                  sincError<byteDepth, 1, true>(phaseIncrement), sincError<byteDepth, 2, false>(phaseIncrement),
		                  sincError<byteDepth, 2, true>(phaseIncrement)});
	}
	return worst;
}

describe sample_reading(
    "Sample reading", $ {
	    it("adds 16-bit samples at a level", _ { expect(nativeErrorOfAll<2>()).to_be_less_than(kRoundingAllowed); });
	    it("adds 24-bit samples at a level", _ { expect(nativeErrorOfAll<3>()).to_be_less_than(kRoundingAllowed); });
	    it("adds 32-bit samples at a level", _ { expect(nativeErrorOfAll<4>()).to_be_less_than(kRoundingAllowed); });

	    it("interpolates 16-bit samples", _ { expect(sincErrorOfAll<2>()).to_be_less_than(kRoundingAllowed); });
	    it("interpolates 24-bit samples", _ { expect(sincErrorOfAll<3>()).to_be_less_than(kRoundingAllowed); });
	    it("interpolates 32-bit samples", _ { expect(sincErrorOfAll<4>()).to_be_less_than(kRoundingAllowed); });

	    it(
	        "adds interpolated frames at a level", _ {
		        const std::vector<int32_t> results{1 << 30, -(1 << 30), 1 << 28, 5 << 20, -1, 1, 1 << 30, 1 << 30,
		                                           0,       0,          0,       0,       0,  0, 0,       0};
		        std::vector<int32_t> out(11, 7);
		        reading::addResults<2, 2>(results.data(), out.data(), 5, 1 << 28, 1 << 20);
		        for (int32_t i = 0; i < 10; i++) {
			        const int64_t expected = 7 + atLevel(results[i], (1 << 28) + (i / 2 + 1) * (1 << 20));
			        expect(std::abs(out[i] - expected)).to_be_less_than(kRoundingAllowed);
		        }
		        expect(out[10]).to_equal(7);
	        });

	    it(
	        "gets back what it wrote to a cache, down to 24 bits", _ {
		        const std::vector<int32_t> values{0x12345678, -0x12345678, INT32_MAX, INT32_MIN, 0x100, 0};
		        std::vector<char> cache(5 * kCacheByteDepth + 8);
		        char* end = reading::writeToCache(cache.data() + 1, values.data(), 5);
		        expect(end - cache.data()).to_equal(1 + 5 * kCacheByteDepth);
		        std::vector<int32_t> out(5);
		        reading::readNative<kCacheByteDepth, 1, 1, false>(cache.data(), out.data(), 5, 1 << 30, 0);
		        for (int32_t i = 0; i < 5; i++) {
			        const int64_t expected = atLevel(values[i] & ~0xFF, 1 << 30);
			        expect(std::abs(out[i] - expected)).to_be_less_than(kRoundingAllowed);
		        }
	        });
    });

} // namespace

CPPSPEC_SPEC(sample_reading)
