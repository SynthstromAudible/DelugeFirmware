#include "CppUTest/TestHarness.h"
#include "definitions_cxx.hpp"
#include "modulation/lfo.h"
#include "util/waves.h"
#include <algorithm>

TEST_GROUP(LFOTest){void setup(){// Set CONG for all tests, so they're deterministic
                                 CONG = 13287131;
}
}
;

TEST(LFOTest, renderGlobalTriangle) {
	LFO lfo;
	LFOConfig conf(LFOType::TRIANGLE);
	lfo.setGlobalInitialPhase(conf);
	int32_t numSamples = 10, phaseIncrement = 100;
	CHECK_EQUAL(0, lfo.render(10, conf, 100));
	CHECK_EQUAL(numSamples * phaseIncrement * 2, lfo.render(0, conf, 0));
}

TEST(LFOTest, renderLocalTriangle) {
	LFO lfo;
	LFOConfig conf(LFOType::TRIANGLE);
	lfo.setLocalInitialPhase(conf);
	CHECK_EQUAL(INT32_MIN, lfo.render(10, conf, 100));
	CHECK_EQUAL(INT32_MIN + 2000, lfo.render(0, conf, 0));
}

TEST(LFOTest, renderGlobalSine) {
	LFO lfo;
	LFOConfig conf(LFOType::SINE);
	lfo.setGlobalInitialPhase(conf);
	// sin(0) == 0
	CHECK_EQUAL(0, lfo.phase);
	lfo.phase = 1024;
	// (2^31)*sin(2*pi*1024/(2^32)) = 3216.99
	CHECK_EQUAL(3216, lfo.render(0, conf, 0));
}

TEST(LFOTest, renderLocalSine) {
	LFO lfo;
	LFOConfig conf(LFOType::SINE);
	lfo.setLocalInitialPhase(conf);
	CHECK_EQUAL(3221225472, lfo.phase);
	// These are nasty numbers, but the first one represents the
	// initial value for a local sine LFO, and a second one is a
	// an arbitray step forward.
	//
	// (2^31)*sin(2*pi*3221225472/(2^32)) = -2147483648 ... close?
	CHECK_EQUAL(-2147418112, lfo.render(10, conf, 100));
	CHECK_EQUAL(-2147418082, lfo.render(0, conf, 0));
}

TEST(LFOTest, renderGSaw) {
	LFO lfo;
	LFOConfig conf(LFOType::SAW);
	lfo.setLocalInitialPhase(conf);
	// Same initial phase for Global and Local.
	uint32_t localPhase = lfo.phase;
	lfo.setGlobalInitialPhase(conf);
	CHECK_EQUAL(localPhase, lfo.phase);
	// Check the values as well.
	CHECK_EQUAL(INT32_MIN, lfo.render(10, conf, 100));
	CHECK_EQUAL(INT32_MIN + 1000, lfo.render(0, conf, 0));
}

TEST(LFOTest, renderSquare) {
	LFO lfo;
	LFOConfig conf(LFOType::SQUARE);
	lfo.setLocalInitialPhase(conf);
	// Same initial phase for Global and Local.
	uint32_t localPhase = lfo.phase;
	lfo.setGlobalInitialPhase(conf);
	CHECK_EQUAL(localPhase, lfo.phase);
	// If you check the implementation, this is supposed to be "negative extreme",
	// but clearly is the positive instead. Oops? Should we change that?
	CHECK_EQUAL(INT32_MAX, lfo.render(0, conf, 0));
	lfo.phase = 0x80000001; // force over phase width
	CHECK_EQUAL(INT32_MIN, lfo.render(0, conf, 0));
}

TEST(LFOTest, renderSampleAndHold) {
	LFO lfo;
	LFOConfig conf(LFOType::SAMPLE_AND_HOLD);
	lfo.setLocalInitialPhase(conf);
	// Same initial phase for Global and Local.
	uint32_t localPhase = lfo.phase;
	conf.syncLevel = SYNC_LEVEL_8TH;
	lfo.setGlobalInitialPhase(conf);
	CHECK_EQUAL(localPhase, lfo.phase);
	CHECK_EQUAL(0, lfo.phase);
	// CHECK_EQUAL evaluates multiple times: get the value just once.
	int32_t value = lfo.render(10, conf, 10);
	CHECK_EQUAL(-1392915738, value);
	CHECK_EQUAL(100, lfo.phase);

	value = lfo.render(10, conf, 10); // no change
	CHECK_EQUAL(-1392915738, value);
	CHECK_EQUAL(200, lfo.phase);

	lfo.phase = 0; // force reset
	value = lfo.render(10, conf, 10);
	CHECK_EQUAL(-28442955, value);
	CHECK_EQUAL(100, lfo.phase);

	value = lfo.render(10, conf, 10); // no change
	CHECK_EQUAL(-28442955, value);
	CHECK_EQUAL(200, lfo.phase);

	lfo.phase = UINT32_MAX; // phase to max, so next will overflow
	value = lfo.render(10, conf, 10);
	CHECK_EQUAL(-1725170056, value);
	CHECK_EQUAL(99, lfo.phase);

	value = lfo.render(10, conf, 10); // no change
	CHECK_EQUAL(-1725170056, value);
	CHECK_EQUAL(199, lfo.phase);
}

TEST(LFOTest, globalSampleAndHoldSurvivesClockResync) {
	LFO lfo;
	LFOConfig conf(LFOType::SAMPLE_AND_HOLD);
	lfo.setGlobalInitialPhase(conf);
	const int32_t held = lfo.render(1, conf, 100);
	CHECK(held != 0);

	// Sound::resyncGlobalLFOs resets the initial phase and then adds the
	// current clock offset. Model successive resyncs within one period.
	for (uint32_t offset = 0x20000000; offset < 0xE0000000; offset += 0x20000000) {
		lfo.setGlobalInitialPhase(conf);
		lfo.phase += offset;
		const int32_t value = lfo.render(1, conf, 100);
		CHECK_EQUAL(held, value);
	}

	lfo.phase = UINT32_MAX;
	const int32_t next = lfo.render(1, conf, 100);
	CHECK(next != held);
	const int32_t retained = lfo.render(1, conf, 100);
	CHECK_EQUAL(next, retained);
}

TEST(LFOTest, globalResyncPreservesRandomWaveformState) {
	for (LFOType type : {LFOType::SAMPLE_AND_HOLD, LFOType::RANDOM_WALK, LFOType::WARBLER}) {
		LFO lfo;
		LFOConfig conf(type);
		lfo.holdValue = 123456;
		lfo.target = 654321;
		lfo.speed = 42;
		lfo.phase = 123;
		lfo.setGlobalInitialPhase(conf);
		CHECK_EQUAL(0, lfo.phase);
		CHECK_EQUAL(123456, lfo.holdValue);
		CHECK_EQUAL(654321, lfo.target);
		CHECK_EQUAL(42, lfo.speed);

		// Per-voice note-on must still start with fresh waveform state.
		lfo.setLocalInitialPhase(conf);
		CHECK_EQUAL(0, lfo.holdValue);
		CHECK_EQUAL(0, lfo.target);
		CHECK_EQUAL(0, lfo.speed);
	}
}

TEST(LFOTest, playbackStartResetsGlobalRandomWaveforms) {
	for (LFOType type : {LFOType::SAMPLE_AND_HOLD, LFOType::RANDOM_WALK, LFOType::WARBLER}) {
		LFO lfo;
		LFOConfig conf(type);
		lfo.holdValue = 123456;
		lfo.target = 654321;
		lfo.speed = 42;
		lfo.phase = 123;
		lfo.setGlobalInitialPhase(conf, true);
		CHECK_EQUAL(0, lfo.phase);
		CHECK_EQUAL(0, lfo.holdValue);
		CHECK_EQUAL(0, lfo.target);
		CHECK_EQUAL(0, lfo.speed);
	}
}

TEST(LFOTest, sampleAndHoldRendersAfterPlaybackRestart) {
	LFO lfo;
	LFOConfig conf(LFOType::SAMPLE_AND_HOLD);
	for (int restart = 0; restart < 2; ++restart) {
		lfo.setGlobalInitialPhase(conf, true);
		CHECK_EQUAL(0, lfo.holdValue);
		const int32_t held = lfo.render(1, conf, 100);
		CHECK(held != 0);
		lfo.setGlobalInitialPhase(conf);
		lfo.phase += 0x20000000;
		const int32_t retained = lfo.render(1, conf, 100);
		CHECK_EQUAL(held, retained);
	}
}

TEST(LFOTest, renderRandomWalk) {
	LFO lfo;
	LFOConfig conf(LFOType::RANDOM_WALK);
	lfo.setLocalInitialPhase(conf);
	// Same initial phase for Global and Local.
	uint32_t localPhase = lfo.phase;
	conf.syncLevel = SYNC_LEVEL_8TH;
	lfo.setGlobalInitialPhase(conf);
	CHECK_EQUAL(localPhase, lfo.phase);
	CHECK_EQUAL(0, lfo.phase);
	// CHECK_EQUAL evaluates multiple times: get the value just once.
	int32_t value = lfo.render(10, conf, 10);
	CHECK_EQUAL(-2948644, value);
	CHECK_EQUAL(100, lfo.phase);

	value = lfo.render(10, conf, 10); // no change
	CHECK_EQUAL(-2948644, value);
	CHECK_EQUAL(200, lfo.phase);

	lfo.phase = 0; // force reset
	value = lfo.render(10, conf, 10);
	CHECK_EQUAL(-78931243, value);
	CHECK_EQUAL(100, lfo.phase);

	value = lfo.render(10, conf, 10); // no change
	CHECK_EQUAL(-78931243, value);
	CHECK_EQUAL(200, lfo.phase);

	lfo.phase = UINT32_MAX; // overflow
	value = lfo.render(10, conf, 10);
	CHECK_EQUAL(-174189095, value);
	CHECK_EQUAL(99, lfo.phase);

	value = lfo.render(10, conf, 10); // no change
	CHECK_EQUAL(-174189095, value);
	CHECK_EQUAL(199, lfo.phase);
}

namespace {
// LFO speeds and their phase increments, as passed to render(). The rate knob alone reaches about 320 Hz: faster needs
// a cable to the rate
struct WarbleRate {
	double hz;
	uint32_t phaseIncrement;
};
constexpr WarbleRate k0Hz18{0.18, 17480};
constexpr WarbleRate k1Hz65{1.65, 160636};
constexpr WarbleRate k15Hz{15, 1476175};
constexpr WarbleRate k46Hz{46, 4474924};
constexpr WarbleRate k139Hz{139, 13565434};
constexpr WarbleRate k422Hz{422, 41122707};
constexpr WarbleRate k1280Hz{1280, 124660736};

// warble() as it was before its step was scaled by the block length
void unscaledWarble(LFO& lfo, int32_t numSamples, uint32_t phaseIncrement) {
	if (lfo.phase + phaseIncrement * numSamples < lfo.phase) {
		lfo.target = CONG;
		lfo.speed = 0;
	}
	auto targetSpeed = static_cast<int32_t>(static_cast<uint32_t>(lfo.target) - static_cast<uint32_t>(lfo.holdValue));
	lfo.speed = lfo.speed + numSamples * (multiply_32x32_rshift32(targetSpeed, phaseIncrement >> 8));
	lfo.holdValue = add_saturate(lfo.holdValue, lfo.speed);
}

// Half the peak-to-peak movement over two LFO cycles, where 1.0 is full scale, averaged over many such windows
double warbleSwing(uint32_t phaseIncrement, int32_t numSamples) {
	constexpr int kNumWindows = 400;
	const double windowLength = 8589934592.0 / phaseIncrement;

	CONG = 13287131;
	LFO lfo;
	uint64_t samplesRendered = 0;
	double total = 0;
	for (int window = 1; window <= kNumWindows; ++window) {
		const auto windowEnd = static_cast<uint64_t>(window * windowLength);
		int32_t low = INT32_MAX;
		int32_t high = INT32_MIN;
		while (samplesRendered < windowEnd) {
			const int32_t value = lfo.render(numSamples, LFOType::WARBLER, phaseIncrement);
			low = std::min(low, value);
			high = std::max(high, value);
			samplesRendered += numSamples;
		}
		total += (static_cast<double>(high) - low) / 4294967296.0;
	}
	return total / kNumWindows;
}
} // namespace

// The warble mod FX renders one sample at a time, so that output must not change
TEST(LFOTest, warbleOneSampleAtATimeIsUnchanged) {
	for (const WarbleRate rate : {k0Hz18, k15Hz, k1280Hz}) {
		const uint32_t phaseIncrement = rate.phaseIncrement * 2; // as render() doubles it for a warble
		LFO lfo;
		LFO reference;
		// Each LFO draws its targets from its own copy of the same random sequence
		uint32_t seed = 13287131;
		uint32_t referenceSeed = seed;
		for (int sample = 0; sample < 1000000; ++sample) {
			jcong = seed;
			lfo.warble(1, phaseIncrement);
			lfo.tick(1, phaseIncrement);
			seed = jcong;

			jcong = referenceSeed;
			unscaledWarble(reference, 1, phaseIncrement);
			reference.tick(1, phaseIncrement);
			referenceSeed = jcong;

			CHECK_EQUAL(reference.holdValue, lfo.holdValue);
		}
	}
}

TEST(LFOTest, warbleSwingDoesNotDependOnBlockSize) {
	struct Limits {
		WarbleRate rate;
		double low;
		double high;    // for blocks of 16 and 32
		double high128; // for blocks of 128
	};
	// At 139 Hz a block of 128 is nearly as long as the time between targets, so the swing is less even there
	for (const Limits limits :
	     {Limits{k0Hz18, 0.85, 1.15, 1.15}, Limits{k1Hz65, 0.85, 1.15, 1.15}, Limits{k15Hz, 0.85, 1.15, 1.15},
	      Limits{k46Hz, 0.85, 1.15, 1.15}, Limits{k139Hz, 0.95, 1.25, 1.55}}) {
		const double oneSampleSwing = warbleSwing(limits.rate.phaseIncrement, 1);
		for (int32_t numSamples : {16, 32, 128}) {
			const double ratio = warbleSwing(limits.rate.phaseIncrement, numSamples) / oneSampleSwing;
			const double high = (numSamples == 128) ? limits.high128 : limits.high;
			CHECK_TEXT(ratio >= limits.low && ratio <= high,
			           StringFromFormat("%g Hz, block %d: swing ratio %f", limits.rate.hz, (int)numSamples, ratio)
			               .asCharString());
		}
	}
}

// Past 139 Hz a long block's step no longer fits 32 bits, so it has to saturate rather than wrap
TEST(LFOTest, warbleNeverStepsBackwardsAtFastRates) {
	for (const WarbleRate rate : {k422Hz, k1280Hz}) {
		for (int32_t numSamples : {64, 128}) {
			LFO lfo;
			for (int block = 0; block < 1000000; ++block) {
				const int32_t previous = lfo.holdValue;
				lfo.render(numSamples, LFOType::WARBLER, rate.phaseIncrement);
				if (lfo.speed > 0) {
					CHECK(lfo.holdValue >= previous);
				}
				else if (lfo.speed < 0) {
					CHECK(lfo.holdValue <= previous);
				}
			}
		}
	}
}

TEST_GROUP(WaveTest){void setup(){}};

TEST(WaveTest, triangle) {
	// low turnover
	CHECK_EQUAL(-2147483647, getTriangle(UINT32_MAX));
	CHECK_EQUAL(-2147483648, getTriangle(0));
	CHECK_EQUAL(-2147483646, getTriangle(1));
	// passing zero up
	CHECK_EQUAL(-2, getTriangle(1073741823));
	CHECK_EQUAL(0, getTriangle(1073741824));
	CHECK_EQUAL(2, getTriangle(1073741825));
	// thigh turnover
	CHECK_EQUAL(2147483646, getTriangle(2147483647u));
	CHECK_EQUAL(2147483647, getTriangle(2147483648u));
	CHECK_EQUAL(2147483645, getTriangle(2147483649u));
	// passing zero down
	CHECK_EQUAL(1, getTriangle(3221225471u));
	CHECK_EQUAL(-1, getTriangle(3221225472u));
}
