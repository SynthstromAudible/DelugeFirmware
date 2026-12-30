// The depth of a DX7 voice's vibrato (DxVoice::compute()), read from the frequency it gives an operator.
#include "CppUTest/TestHarness.h"
#include "dsp/dx/engine.h"
#include "dsp/dx/math_lut.h"
#include <cmath>
#include <cstdint>

namespace {
constexpr int32_t kBlock = 64;

// Keeps the frequency it's given instead of rendering: the operators' rendering is ARM-only.
class FrequencyCore final : public FmCore {
public:
	int32_t frequency = 0;
	void render(int32_t* /*output*/, int /*n*/, FmOpParams* params, int /*algorithm*/, int32_t* /*fb_buf*/,
	            int32_t /*feedback_gain*/) override {
		frequency = params[0].freq;
	}
};

// How far the LFO at its peak raises the pitch, in cents, at the highest pitch mod sensitivity.
double vibratoCents(uint8_t depth) {
	FrequencyCore core;
	DxPatch patch;
	patch.core = &core;
	patch.params[138] = 0; // LFO delay
	patch.params[139] = depth;
	patch.params[143] = 7; // pitch mod sensitivity

	DxVoice voice;
	voice.init(patch, 60, 100);
	DxVoiceCtrl controls;
	int32_t buffer[kBlock] = {};

	patch.lfo_value = 1 << 23; // the LFO's centre
	voice.compute(buffer, kBlock, 0, &patch, &controls);
	const double centre = core.frequency;
	patch.lfo_value = 1 << 24; // its peak
	voice.compute(buffer, kBlock, 0, &patch, &controls);
	return 1200 * std::log2(core.frequency / centre);
}
} // namespace

// getDxEngine() allocates the engine from memory the tests don't have, so it's set up here as it does.
TEST_GROUP(Dx7VibratoTests) {
	DxEngine engine;

	void setup() override {
		dxEngine = &engine;
		dx_init_lut_data();
		PitchEnv::init(44100);
		Env::init_sr(44100);
	}
	void teardown() override {
		dxEngine = nullptr;
	}
};

TEST(Dx7VibratoTests, VibratoDeepensOverTheWholeDepthRange) {
	double previous = vibratoCents(0);
	DOUBLES_EQUAL(0, previous, 0.1);
	for (int32_t depth = 1; depth <= 99; ++depth) {
		const double cents = vibratoCents(depth);
		CHECK(cents > previous);
		previous = cents;
	}
	// Twice the depth at 50: the scaled depths are 128 and 255 of 256.
	DOUBLES_EQUAL(1190.6, previous, 2);
	DOUBLES_EQUAL(597.7, vibratoCents(50), 2);
}

// The product is held at its deepest, not wrapped, whatever depth a patch has.
TEST(Dx7VibratoTests, ADepthPastTheRangeIsHeldAtTheDeepest) {
	DOUBLES_EQUAL(vibratoCents(99), vibratoCents(127), 5);
}
