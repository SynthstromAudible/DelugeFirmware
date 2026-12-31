#include "dsp/delay/delay.h"
#include "dsp/delay/delay_buffer.h"
#include "memory/memory_allocator_interface.h"

#include "cppspec.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <limits>
#include <numbers>
#include <random>
#include <span>
#include <vector>

// The delay reads and writes a resampling buffer a block at a time. Here that's held to what the per-sample functions
// (advance(), clearAndMoveOn(), writeResampled()) do with the same input, for buffers from tiny to normal and for the
// rate moving about on either side of the native one.

void* allocLowSpeed(uint32_t requiredSize, void*) {
	return calloc(1, requiredSize);
}
extern "C" void delugeDealloc(void* address) {
	free(address);
}

// What Delay uses of the app, which a spec can't link
int32_t spareRenderingBuffer[4][SSI_TX_BUFFER_NUM_SAMPLES];
namespace AudioEngine {
extern bool renderInStereo;
bool renderInStereo = true;
} // namespace AudioEngine

namespace {

constexpr int32_t kInputPeakBits = 27;
// Weights are only good to 15 or so bits. So right at the edge of a triangle, where the weight should reach zero, one
// version may write a trace of the input where the other writes nothing. A misplaced write is out by thousands of times
// more than this
constexpr int64_t kWriteTolerance = 1 << (kInputPeakBits - 12);

int64_t largestDifference(std::span<const StereoSample> a, std::span<const StereoSample> b) {
	int64_t largest = 0;
	for (size_t i = 0; i < a.size(); i++) {
		largest = std::max(largest, std::abs((int64_t)a[i].l - b[i].l));
		largest = std::max(largest, std::abs((int64_t)a[i].r - b[i].r));
	}
	return largest;
}

uint32_t nativeRateFor(size_t size) {
	return (uint64_t)DelayBuffer::kNeutralSize * kMaxSampleValue / size;
}

// The delay's rate is a positive int32_t, which limits how fast the smaller buffers can go
double highestSpeedFor(size_t size) {
	return (double)std::numeric_limits<int32_t>::max() / nativeRateFor(size);
}

struct Results {
	int64_t readDifference = 0;
	int64_t bufferDifference = 0;
	int32_t positionMismatches = 0;
	int32_t wrapMismatches = 0;
	int32_t moveMismatches = 0;
	int32_t wraps = 0;
	int32_t sizeMismatches = 0;
};

/// Run a pair of buffers alongside each other, one by blocks and one by samples. If reading, the read is done and then
/// the write from the same place, as for the delay's primary buffer; otherwise just a clearing write, as for its
/// secondary one
Results compare(size_t size, double lowestSpeed, double highestSpeed, bool reading) {
	std::mt19937 random{1};
	auto between = [&](double low, double high) { return std::uniform_real_distribution<double>{low, high}(random); };

	uint32_t nativeRate = nativeRateFor(size);
	Results results;
	DelayBuffer blocks;
	DelayBuffer samples;
	blocks.init(nativeRate);
	samples.init(nativeRate);
	results.sizeMismatches += blocks.size() != size || samples.size() != size;
	for (DelayBuffer* buffer : {&blocks, &samples}) {
		std::fill(buffer->begin(), buffer->end(), StereoSample{0, 0});
	}

	for (int32_t block = 0; block < 750; block++) {
		std::vector<StereoSample> input(1 + random() % 128);
		for (StereoSample& sample : input) {
			sample = {(int32_t)random() >> (31 - kInputPeakBits), (int32_t)random() >> (31 - kInputPeakBits)};
		}
		int32_t rate = nativeRate * between(lowestSpeed, highestSpeed);
		blocks.setupForRender(rate);
		samples.setupForRender(rate);
		if (blocks.isNative()) {
			continue;
		}

		bool blocksWrapped = false;
		bool samplesWrapped = false;
		if (reading) {
			struct Position {
				StereoSample* current;
				uint32_t longPos;
				uint8_t lastShortPos;
			};
			auto save = [](DelayBuffer& b) { return Position{&b.current(), b.longPos, b.lastShortPos}; };
			auto restore = [](DelayBuffer& b, Position position) {
				b.setCurrent(position.current);
				b.longPos = position.longPos;
				b.lastShortPos = position.lastShortPos;
			};
			Position blocksStart = save(blocks);
			Position samplesStart = save(samples);

			std::vector<StereoSample> blocksRead(input.size());
			std::vector<StereoSample> samplesRead(input.size());
			// Compare the reads alone, from identical contents
			std::copy(samples.begin(), samples.end(), blocks.begin());
			blocksWrapped = blocks.clearAndReadResampled(blocksRead);
			for (StereoSample& sample : samplesRead) {
				int32_t strength2 =
				    samples.advance([&] { samplesWrapped = samples.clearAndMoveOn() || samplesWrapped; });
				int32_t strength1 = 65536 - strength2;
				StereoSample* next = &samples.current() + 1;
				if (next == samples.end()) {
					next = samples.begin();
				}
				sample.l = (multiply_32x32_rshift32(samples.current().l, strength1 << 14)
				            + multiply_32x32_rshift32(next->l, strength2 << 14))
				           << 2;
				sample.r = (multiply_32x32_rshift32(samples.current().r, strength1 << 14)
				            + multiply_32x32_rshift32(next->r, strength2 << 14))
				           << 2;
			}
			results.readDifference = std::max(results.readDifference, largestDifference(blocksRead, samplesRead));

			restore(blocks, blocksStart);
			restore(samples, samplesStart);
			blocks.writeResampledBlock(input, false);
			for (StereoSample sample : input) {
				int32_t strength2 = samples.advance([&] { samples.moveOn(); });
				samples.writeResampled(sample, 65536 - strength2, strength2);
			}
		}
		else {
			auto written = blocks.writeResampledBlock(input, true);
			blocksWrapped = written.wrapped;
			int32_t samplesMovedOn = 0;
			for (StereoSample sample : input) {
				int32_t strength2 = samples.advance([&] {
					samplesWrapped = samples.clearAndMoveOn() || samplesWrapped;
					samplesMovedOn++;
				});
				samples.writeResampled(sample, 65536 - strength2, strength2);
			}
			results.moveMismatches += written.samplesMovedOn != samplesMovedOn;
		}

		results.wraps += samplesWrapped;
		results.wrapMismatches += blocksWrapped != samplesWrapped;
		results.positionMismatches += (&blocks.current() - blocks.begin()) != (&samples.current() - samples.begin());
		results.positionMismatches += (blocks.longPos & 0xFFFFFF) != (samples.longPos & 0xFFFFFF);
		results.bufferDifference =
		    std::max(results.bufferDifference,
		             largestDifference({blocks.begin(), blocks.end()}, {samples.begin(), samples.end()}));
	}
	return results;
}

/// The most the delay's output moves by from one sample to the next, when fed a low sine while the rate sweeps by this
/// many octaves either way. A dropout, however short, is a jump of its own height
struct Sweep {
	int32_t largestStep = 0;
	int32_t peak = 0;
	int32_t bufferSwaps = 0;
};
Sweep sweep(double octaves, int32_t period) {
	Delay delay;
	delay.pingPong = false;
	delay.syncLevel = SYNC_LEVEL_NONE;
	delay.countCyclesWithoutChange = 0;
	delay.userRateLastTime = 0;

	Sweep result;
	std::mt19937 random{1};
	const StereoSample* secondary = nullptr;
	int32_t last = 0;
	for (int32_t t = 0; t < 400000;) {
		std::vector<StereoSample> buffer(1 + random() % SSI_TX_BUFFER_NUM_SAMPLES);
		std::vector<int32_t> dry(buffer.size());
		for (size_t i = 0; i < buffer.size(); i++) {
			dry[i] = 50000000 * std::sin((t + i) * 2 * std::numbers::pi / 8000);
			buffer[i] = {dry[i], dry[i]};
		}
		Delay::State state{};
		state.userDelayRate = kMaxSampleValue * 2 * std::exp2(octaves * std::sin(t * 2 * std::numbers::pi / period));
		state.delayFeedbackAmount = 300000000;
		delay.setupWorkingState(state, 0, true);
		delay.process(buffer, state);

		const StereoSample* newSecondary = delay.secondaryBuffer.isActive() ? delay.secondaryBuffer.begin() : nullptr;
		result.bufferSwaps += secondary != nullptr && newSecondary != secondary;
		secondary = newSecondary;
		for (size_t i = 0; i < buffer.size(); i++) {
			int32_t wet = buffer[i].l - dry[i];
			if (t > 40000) { // By when the echoes are well established
				result.largestStep = std::max(result.largestStep, std::abs(wet - last));
				result.peak = std::max(result.peak, std::abs(wet));
			}
			last = wet;
		}
		t += buffer.size();
	}
	return result;
}

struct Speeds {
	const char* name;
	double lowest;
	double highest;
};

} // namespace

// clang-format off
describe delay_buffer("Resampling a delay buffer a block at a time", ${
	static constexpr Speeds kSpeeds[] = {
		{"far below the native rate", 0.05, 0.5},
		{"below the native rate", 0.5, 0.999},
		{"up to 1.5x the native rate", 1.001, 1.49},
		{"up to 2x the native rate", 1.5, 1.99},
		{"up to 8x the native rate", 2, 7.9},
		{"beyond 8x the native rate", 8.1, 20},
		{"either side of the native rate", 0.9, 1.1},
	};
	for (const Speeds& speeds : kSpeeds) {
		context(speeds.name, _ {
			for (bool reading : {true, false}) {
				it(reading ? "reads and writes back like the per-sample functions"
				           : "clears and writes like the per-sample functions", _ {
					for (size_t size : {130, 300, 1000, 9000}) { // 128 is the smallest a rate can ask for
						double highest = std::min(speeds.highest, highestSpeedFor(size));
						if (highest <= speeds.lowest) {
							continue;
						}
						Results results = compare(size, speeds.lowest, highest, reading);
						expect(results.sizeMismatches).to_equal(0);
						expect(results.readDifference).to_equal(int64_t{0});
						expect(results.bufferDifference).to_be_less_than(kWriteTolerance);
						expect(results.positionMismatches).to_equal(0);
						expect(results.wrapMismatches).to_equal(0);
						expect(results.moveMismatches).to_equal(0);
						expect(results.wraps).to_be_greater_than(0);
					}
				});
			}
		});
	}

	context("as the delay changes buffers", _ {
		// Sweeping past an octave replaces the buffer over and over. For most of each replacement the old one is no
		// longer written to, so reading it for too long would drop out. The widest sweep is fast enough that the buffers
		// have to be swapped part way through a window. It also raises the echoes' pitch enough to move by 0.3 of their
		// peak in one sample without any dropout
		it("has no dropouts", _ {
			for (double octaves : {1.2, 2., 3., 4.5}) {
				for (int32_t period : {15000, 40000}) {
					Sweep result = sweep(octaves, period);
					expect(result.bufferSwaps).to_be_greater_than(5);
					expect(result.peak).to_be_greater_than(1000000);
					expect(result.largestStep).to_be_less_than(result.peak / 5 * 2);
				}
			}
		});
	});
});

CPPSPEC_SPEC(delay_buffer);
