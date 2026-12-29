// The level the mod FX play at. Warble and dimension play wet only, and used to be up to 6 dB louder than the sound
// without them.
#include "CppUTest/TestHarness.h"
#include "instruments.h"
#include "model/mod_controllable/ModFXProcessor.h"
#include "util/functions.h"
#include <array>
#include <cmath>
#include <limits>
#include <numbers>
#include <vector>

namespace {
constexpr int32_t kMin = std::numeric_limits<int32_t>::min();
constexpr int32_t kMax = std::numeric_limits<int32_t>::max();
constexpr int32_t kStartVolume = 1 << 27;

class Effect {
public:
	explicit Effect(ModFXType type) : type_(type) {
		modfx().setupBuffer();
		set(params::UNPATCHED_MOD_FX_OFFSET, 0);
		set(params::UNPATCHED_MOD_FX_FEEDBACK, kMin);
	}
	void set(int32_t p, int32_t value) {
		params().getUnpatchedParamSet()->params[p].setCurrentValueBasicForSetup(value);
	}
	// Runs the effect, at no depth, and returns the volume it leaves for what follows.
	int32_t process(std::span<StereoSample> buffer) {
		int32_t volume = kStartVolume;
		modfx().processModFX(buffer, type_, 1 << 20, 0, &volume, &params(), true);
		return volume;
	}
	int32_t volumeAtFeedback(int32_t feedback) {
		set(params::UNPATCHED_MOD_FX_FEEDBACK, feedback);
		std::array<StereoSample, 1> buffer{};
		return process(buffer);
	}

private:
	ModFXProcessor& modfx() { return world_.synth->modfx; }
	ParamManager& params() { return world_.synth_clip->paramManager; }

	Instruments world_;
	ModFXType type_;
};

constexpr std::array<int32_t, 4> kFeedbacks{kMin, 0, 0x20000000, kMax};

void checkVolumes(ModFXType type, std::array<int32_t, 4> const& expected) {
	Effect effect(type);
	for (size_t i = 0; i < kFeedbacks.size(); ++i) {
		CHECK_EQUAL(expected[i], effect.volumeAtFeedback(kFeedbacks[i]));
	}
}

double power(std::span<const StereoSample> samples) {
	double sum = 0;
	for (StereoSample const& sample : samples) {
		sum += static_cast<double>(sample.l) * sample.l;
	}
	return sum;
}
} // namespace

TEST_GROUP(ModFXLevelTests){};

TEST(ModFXLevelTests, FlangerAndPhaserKeepTheirVolume) {
	checkVolumes(ModFXType::FLANGER, {134217726, 130862826, 120482796, 54360424});
	checkVolumes(ModFXType::PHASER, {67108863, 65431413, 60241398, 27180212});
}

TEST(ModFXLevelTests, WarbleAndDimensionVolumeIgnoresFeedback) {
	checkVolumes(ModFXType::WARBLE, {75297382, 75297382, 75297382, 75297382});
	checkVolumes(ModFXType::DIMENSION, {75297382, 75297382, 75297382, 75297382});
}

TEST(ModFXLevelTests, WarbleAndDimensionPlayAtPlusOneDb) {
	for (ModFXType type : {ModFXType::WARBLE, ModFXType::DIMENSION}) {
		Effect effect(type);
		constexpr size_t kSettle = 4096;
		std::vector<StereoSample> input(kSettle + 4000); // 40 cycles after it settles
		for (size_t i = 0; i < input.size(); ++i) {
			const double phase = 2 * std::numbers::pi * 441 * static_cast<double>(i) / 44100;
			input[i] = StereoSample::fromMono(static_cast<int32_t>((1 << 24) * std::sin(phase)));
		}
		std::vector<StereoSample> output = input;
		const double volume = static_cast<double>(effect.process(output)) / kStartVolume;
		const double gain = power(std::span(output).subspan(kSettle)) / power(std::span(input).subspan(kSettle));
		DOUBLES_EQUAL(1.0, (10 * std::log10(gain)) + (20 * std::log10(volume)), 0.2);
	}
}

TEST(ModFXLevelTests, OldLevelOverNew) {
	DOUBLES_EQUAL(5.02, modfx::legacyLevelDB(ModFXType::WARBLE, kMin), 0.01);
	DOUBLES_EQUAL(4.80, modfx::legacyLevelDB(ModFXType::WARBLE, 0), 0.01);
	DOUBLES_EQUAL(-2.83, modfx::legacyLevelDB(ModFXType::WARBLE, kMax), 0.01);
	DOUBLES_EQUAL(2.01, modfx::legacyLevelDB(ModFXType::DIMENSION, 0), 0.01);
	DOUBLES_EQUAL(0, modfx::legacyLevelDB(ModFXType::FLANGER, 0), 0);
}
