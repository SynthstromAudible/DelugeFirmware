// Sound::render()'s shortcuts against what they stand in for: the effects that run on one channel for two equal ones,
// and what stands in for a filter that's wide open.
#include "instruments.h"
#include "model/voice/voice.h"
#include "model/voice/voice_sample.h"
#include "modulation/patch/patcher.h"
#include "processing/engines/audio_engine.h"
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <functional>
#include <limits>
#include <random>
#include <span>
#include <tuple>
#include <vector>

namespace {

constexpr int32_t kOff = std::numeric_limits<int32_t>::min();
constexpr size_t kBlock = 64;

// The EQ is Sound::render()'s to call, not ours
struct Effects : ModControllableAudio {
	using Stereo = void (ModControllableAudio::*)(std::span<StereoSample>, ParamManager*, int32_t, int32_t);
	using Mono = void (ModControllableAudio::*)(std::span<q31_t>, ParamManager*, int32_t, int32_t);
	static constexpr Stereo kStereoEQ = &Effects::processEQ;
	static constexpr Mono kMonoEQ = &Effects::processEQ;
	static constexpr auto kEQIsMono = &Effects::eqIsMono;
	static constexpr auto kDecimationIsMono = &Effects::decimationIsMono;
};

} // namespace

TEST_GROUP(SoundRender) {
	Instruments instruments;
	SoundInstrument& synth = *instruments.synth;
	ParamManagerForTimeline& params_ = instruments.synth_clip->paramManager;
	std::array<char, MODEL_STACK_MAX_SIZE> stack_memory{};

	void teardown() override {
		AudioEngine::VoicePool::get().clear(); // Its storage is made with its first voice, and kept
	}

	void patched(int32_t p, int32_t value) {
		params_.getPatchedParamSet()->params[p].setCurrentValueBasicForSetup(value);
	}
	void unpatched(int32_t p, int32_t value) {
		params_.getUnpatchedParamSet()->params[p].setCurrentValueBasicForSetup(value);
	}

	// Two sounds get the same blocks. One always takes them as two equal channels, the other as one channel but for a
	// block now and then, so that each way has to leave the state the other needs
	template <typename InStereo, typename InMono>
	void checkMonoMatchesStereo(InStereo in_stereo, InMono in_mono) {
		std::mt19937 random(1);
		for (int32_t block = 0; block < 60; block++) {
			const size_t frames = 1 + random() % 128;
			std::vector<q31_t> mono(frames);
			std::ranges::generate(mono, [&] { return static_cast<int32_t>(random()) >> 6; });
			std::vector<StereoSample> expected(frames);
			std::ranges::transform(mono, expected.begin(), StereoSample::fromMono);
			std::vector<StereoSample> result = expected;

			int32_t expected_volume = 1 << 27;
			int32_t result_volume = 1 << 27;
			in_stereo(synth, std::span(expected), &expected_volume);
			if (block % 7 == 3) {
				in_stereo(*instruments.drum, std::span(result), &result_volume);
			}
			else {
				in_mono(*instruments.drum, std::span(mono), &result_volume);
				std::ranges::transform(mono, result.begin(), StereoSample::fromMono);
			}
			LONGS_EQUAL(expected_volume, result_volume);
			for (size_t i = 0; i < frames; i++) {
				LONGS_EQUAL(expected[i].l, result[i].l);
				LONGS_EQUAL(expected[i].r, result[i].r);
			}
		}
	}

	void checkDistortion(DistortionMode mode, int32_t bitcrushing, int32_t decimation) {
		synth.distortionMode = instruments.drum->distortionMode = mode;
		unpatched(params::UNPATCHED_BITCRUSHING, bitcrushing);
		unpatched(params::UNPATCHED_SAMPLE_RATE_REDUCTION, decimation);
		auto distort = [&](Sound& sound, auto buffer, int32_t* volume) {
			sound.processSRRAndBitcrushing(buffer, volume, &params_, 1.f);
			CHECK_TRUE((sound.*Effects::kDecimationIsMono)(decimation));
		};
		checkMonoMatchesStereo(distort, distort);
	}

	// The left channel of a note, with `before_block` called ahead of each of its renders
	template <typename BeforeBlock>
	std::vector<int32_t> renderNote(BeforeBlock before_block) {
		synth.setupPatchingForAllParamManagers(instruments.song);
		synth.patcher.performInitialPatching(synth, params_);
		std::array<int16_t, kNumExpressionDimensions> mpe{};
		ModelStackWithThreeMainThings* stack = instruments.stack(stack_memory)
		                                           ->addTimelineCounter(instruments.synth_clip)
		                                           ->addOtherTwoThingsButNoNoteRow(&synth, &params_);
		synth.noteOnPostArpeggiator(stack->addSoundFlags(), 57, 57, 100, mpe.data(), 0, 0, 0);
		std::vector<int32_t> out;
		for (int32_t block = 0; block < 2 * kHalf; block++) {
			before_block(block);
			std::array<StereoSample, kBlock> output{};
			std::array<int32_t, kBlock> reverb{};
			synth.render(stack, output, reverb.data(), 0);
			AudioEngine::audioSampleTimer += kBlock;
			std::ranges::transform(output, std::back_inserter(out), &StereoSample::l);
		}
		synth.killAllVoices();
		return out;
	}

	// A note with something patched to one of a filter's params, which lets go of it (it's wide open), and after a
	// while moves it a little. `filter_in_first` moves it for the first block too, after which the real filter stays in
	std::vector<int32_t> renderFilteredNote(bool filter_in_first) {
		return renderNote([&](int32_t block) {
			const bool pulled = block >= kHalf || (filter_in_first && block < 4);
			for (auto& voice : synth.voices()) {
				voice->expressionEventImmediate(synth, pulled ? 0x08000000 : 0,
				                                util::to_underlying(PatchSource::AFTERTOUCH));
			}
		});
	}
	static constexpr int32_t kHalf = 480; // Long enough for the high-passes to have taken DC out

	void setUpFilteredNote() {
		AudioEngine::renderInStereo = true;
		AudioEngine::cpuDireness = 0;
		synth.sources[0].oscType = OscType::SINE;
		synth.oscRetriggerPhase[0] = 0;
		synth.modulatorRetriggerPhase[0] = 0;
		synth.lpfMode = FilterMode::TRANSISTOR_24DB;
		patched(params::LOCAL_OSC_A_VOLUME, std::numeric_limits<int32_t>::max());
		patched(params::LOCAL_OSC_B_VOLUME, kOff);
		patched(params::LOCAL_ENV_0_SUSTAIN, std::numeric_limits<int32_t>::max());
		patched(params::LOCAL_LPF_FREQ, std::numeric_limits<int32_t>::max());
		patched(params::LOCAL_LPF_RESONANCE, kOff);
		params_.getPatchCableSet()->numPatchCables = 1;
		patchAftertouchTo(params::LOCAL_LPF_FREQ, -0x20000000);
	}

	// So loud that there's no room for the open ladder's gain in the voice's level
	void setUpVeryLoudNote() {
		setUpFilteredNote();
		PatchCableSet& cables = *params_.getPatchCableSet();
		patched(params::LOCAL_VOLUME, std::numeric_limits<int32_t>::max());
		patched(params::LOCAL_OSC_A_VOLUME, 0);
		cables.patchCables[1].setup(PatchSource::VELOCITY, params::LOCAL_VOLUME, 0x3FFFFFFF);
		cables.patchCables[2].setup(PatchSource::NOTE, params::LOCAL_VOLUME, 0x3FFFFFFF);
		cables.patchCables[3].setup(PatchSource::ENVELOPE_1, params::LOCAL_VOLUME, 0x3FFFFFFF);
		cables.numPatchCables = 4;
		patched(params::LOCAL_ENV_1_SUSTAIN, std::numeric_limits<int32_t>::max());
	}

	// Swaps the open low-pass for an open high-pass
	void setUpHighPassedNote(FilterMode mode) {
		setUpFilteredNote();
		synth.hpfMode = mode;
		patched(params::LOCAL_HPF_FREQ, kOff);
		patched(params::LOCAL_HPF_RESONANCE, kOff);
		patched(params::LOCAL_HPF_MORPH, kOff);
		patchAftertouchTo(params::LOCAL_HPF_FREQ, 0x20000000);
	}
	static constexpr std::array kHighPasses{FilterMode::HPLADDER, FilterMode::SVF_BAND, FilterMode::SVF_NOTCH};

	static int32_t knob(int32_t position) {
		return static_cast<int32_t>(position * 85899345LL + kOff);
	}

	void patchAftertouchTo(int32_t p, int32_t amount) {
		params_.getPatchCableSet()->patchCables[0].setup(PatchSource::AFTERTOUCH, p, amount);
	}

	// Some of a note's blocks
	static std::span<const int32_t> blocks(std::span<const int32_t> note, int32_t from, int32_t to) {
		return note.subspan(from * kBlock, (to - from) * kBlock);
	}
	static double power(std::span<const int32_t> samples) {
		double sum = 0;
		for (int32_t sample : samples) {
			sum += static_cast<double>(sample) * sample;
		}
		return sum / static_cast<double>(samples.size());
	}
	// A click is a step well past the signal's own
	static constexpr double kClick = 1.25;
	static double biggestStep(std::span<const int32_t> samples) {
		int32_t biggest = 0;
		for (size_t i = 1; i < samples.size(); i++) {
			biggest = std::max(biggest, std::abs(samples[i] - samples[i - 1]));
		}
		return biggest;
	}

	void checkOpenFilterKeepsLevel() {
		const std::vector<int32_t> filtered = renderFilteredNote(true);
		const std::vector<int32_t> open = renderFilteredNote(false);

		const double expected = power(blocks(filtered, kHalf - 40, kHalf));
		CHECK_TRUE(expected > 1e6);
		DOUBLES_EQUAL(0, 10 * std::log10(power(blocks(open, kHalf - 40, kHalf)) / expected), 0.15);
		// And the filter comes in without a click
		CHECK_TRUE(biggestStep(blocks(open, kHalf - 1, kHalf + 10))
		           < kClick * biggestStep(blocks(filtered, kHalf - 40, 2 * kHalf)));
	}
};

TEST(SoundRender, SmoothBitcrushInMono) {
	checkDistortion(DistortionMode::SMOOTH, 0x10000000, kOff);
}

TEST(SoundRender, SmoothDecimationInMono) {
	checkDistortion(DistortionMode::SMOOTH, 0x10000000, 0);
}

TEST(SoundRender, LegacyBitcrushInMono) {
	checkDistortion(DistortionMode::LEGACY, 0x10000000, kOff);
}

TEST(SoundRender, LegacyDecimationInMono) {
	checkDistortion(DistortionMode::LEGACY, 0x10000000, 0);
}

TEST(SoundRender, EQInMono) {
	for (auto [bass, treble] : {std::pair{0x30000000, 0}, {0, -0x30000000}, {-0x30000000, 0x20000000}}) {
		checkMonoMatchesStereo(
		    [&](Sound& sound, std::span<StereoSample> buffer, int32_t*) {
			    (sound.*Effects::kStereoEQ)(buffer, &params_, bass, treble);
			    CHECK_TRUE((sound.*Effects::kEQIsMono)(bass, treble));
		    },
		    [&](Sound& sound, std::span<q31_t> buffer, int32_t*) {
			    (sound.*Effects::kMonoEQ)(buffer, &params_, bass, treble);
		    });
	}
}

TEST(SoundRender, PhaserInMono) {
	constexpr int32_t kRate = 2000000;
	constexpr int32_t kDepth = 0x40000000;
	unpatched(params::UNPATCHED_MOD_FX_FEEDBACK, 0x20000000);
	checkMonoMatchesStereo(
	    [&](Sound& sound, std::span<StereoSample> buffer, int32_t* volume) {
		    sound.modfx.processModFX(buffer, ModFXType::PHASER, kRate, kDepth, volume, &params_, true);
		    CHECK_TRUE(sound.modfx.phaserMemoryIsMono());
	    },
	    [&](Sound& sound, std::span<q31_t> buffer, int32_t* volume) {
		    sound.modfx.processPhaserInMono(buffer, kRate, kDepth, volume, &params_, true);
	    });
}

TEST(SoundRender, EffectsAreNotMonoAfterStereo) {
	// Reached through `synth`, the test's own member, GCC's UBSan build of these calls reads `this` before it's set
	Sound& sound = synth;
	std::vector<StereoSample> wide(64);
	std::ranges::generate(wide, [n = 0]() mutable { return StereoSample{.l = ++n << 20, .r = -n << 18}; });
	int32_t volume = 1 << 27;

	unpatched(params::UNPATCHED_SAMPLE_RATE_REDUCTION, 0);
	for (DistortionMode mode : {DistortionMode::SMOOTH, DistortionMode::LEGACY}) {
		synth.distortionMode = mode;
		auto buffer = wide;
		synth.processSRRAndBitcrushing(std::span(buffer), &volume, &params_, 1.f);
		CHECK_FALSE((sound.*Effects::kDecimationIsMono)(0));
	}
	auto buffer = wide;
	(sound.*Effects::kStereoEQ)(buffer, &params_, 0x30000000, 0x30000000);
	CHECK_FALSE((sound.*Effects::kEQIsMono)(0x30000000, 0));
	CHECK_FALSE((sound.*Effects::kEQIsMono)(0, 0x30000000));
	buffer = wide;
	synth.modfx.processModFX(buffer, ModFXType::PHASER, 2000000, 0x40000000, &volume, &params_, true);
	CHECK_FALSE(synth.modfx.phaserMemoryIsMono());
}

TEST(SoundRender, OpenLowPassKeepsLevel) {
	setUpFilteredNote();
	for (FilterMode mode : {FilterMode::TRANSISTOR_12DB, FilterMode::TRANSISTOR_24DB}) {
		synth.lpfMode = mode;
		for (int32_t resonance : {0, 5, 12, 25}) {
			patched(params::LOCAL_LPF_RESONANCE, knob(resonance));
			checkOpenFilterKeepsLevel();
		}
	}
}

// The open ladder's gain goes on along with the voice's level, in each of the ways there are to apply that
TEST(SoundRender, OpenLowPassKeepsLevelInStereoUnison) {
	setUpFilteredNote();
	synth.numUnison = 2;
	synth.unisonStereoSpread = 25;
	for (int32_t saturation : {kOff, 0}) {
		unpatched(params::UNPATCHED_SATURATION, saturation);
		checkOpenFilterKeepsLevel();
	}
	synth.distortionMode = DistortionMode::LEGACY;
	synth.clippingAmount = 5;
	checkOpenFilterKeepsLevel();
}

TEST(SoundRender, OpenLowPassKeepsLevelInVeryLoudNote) {
	setUpVeryLoudNote();
	checkOpenFilterKeepsLevel();
}

// The level goes up and down with each render, to where it has no room for the gain and back
TEST(SoundRender, OpenLowPassFollowsMovingLevel) {
	setUpVeryLoudNote();
	PatchCableSet& cables = *params_.getPatchCableSet();
	cables.patchCables[4].setup(PatchSource::Y, params::LOCAL_VOLUME, 0x3FFFFFFF);
	cables.numPatchCables = 5;
	auto render = [&](bool filter_in_first) {
		return renderNote([&](int32_t block) {
			const int32_t phase = block % 32;
			for (auto& voice : synth.voices()) {
				voice->expressionEventImmediate(synth, filter_in_first && block < 4 ? 0x08000000 : 0,
				                                util::to_underlying(PatchSource::AFTERTOUCH));
				voice->expressionEventImmediate(synth, -(phase < 16 ? phase : 32 - phase) * 0x07000000,
				                                util::to_underlying(PatchSource::Y));
			}
		});
	};
	const std::vector<int32_t> filtered = render(true);
	const std::vector<int32_t> open = render(false);
	std::vector<int32_t> difference(open.size());
	std::ranges::transform(open, filtered, difference.begin(), std::minus{});
	// The ladder's delay of a third of a sample makes for 1% of it
	CHECK_TRUE(power(blocks(difference, 40, 2 * kHalf)) < 0.015 * 0.015 * power(blocks(filtered, 40, 2 * kHalf)));
}

// The gain that makes up for the ladder's goes in ahead of the wavefolder, so it can't be left out along with it
TEST(SoundRender, OpenLowPassKeepsLevelAfterWavefolder) {
	setUpFilteredNote();
	patched(params::LOCAL_FOLD, 0);
	for (FilterMode mode : {FilterMode::TRANSISTOR_12DB, FilterMode::TRANSISTOR_24DB}) {
		synth.lpfMode = mode;
		checkOpenFilterKeepsLevel();
	}
}

TEST(SoundRender, OpenLowPassKeepsLevelWithResonantHighPass) {
	setUpFilteredNote();
	synth.hpfMode = FilterMode::HPLADDER;
	patched(params::LOCAL_HPF_FREQ, -0x20000000);
	patched(params::LOCAL_HPF_RESONANCE, 1000000000);
	for (FilterMode mode : {FilterMode::TRANSISTOR_12DB, FilterMode::TRANSISTOR_24DB}) {
		synth.lpfMode = mode;
		for (FilterRoute route : {FilterRoute::HIGH_TO_LOW, FilterRoute::LOW_TO_HIGH, FilterRoute::PARALLEL}) {
			synth.filterRoute = route;
			checkOpenFilterKeepsLevel();
		}
	}
}

TEST(SoundRender, OpenLowPassKeepsLevelInFM) {
	synth.synthMode = SynthMode::FM;
	setUpFilteredNote();
	patched(params::LOCAL_MODULATOR_0_VOLUME, kOff);
	patched(params::LOCAL_MODULATOR_1_VOLUME, kOff);
	for (FilterMode mode : {FilterMode::TRANSISTOR_12DB, FilterMode::TRANSISTOR_24DB}) {
		synth.lpfMode = mode;
		checkOpenFilterKeepsLevel();
	}
}

TEST(SoundRender, OpenHighPassKeepsLevel) {
	for (FilterMode mode : kHighPasses) {
		setUpHighPassedNote(mode);
		for (int32_t resonance : {0, 5, 12, 19, 25, 50}) {
			patched(params::LOCAL_HPF_RESONANCE, knob(resonance));
			checkOpenFilterKeepsLevel();
		}
	}
}

TEST(SoundRender, OpenHighPassKeepsLevelWithLowPass) {
	for (FilterMode mode : kHighPasses) {
		setUpHighPassedNote(mode);
		patched(params::LOCAL_LPF_FREQ, 0x20000000);
		patched(params::LOCAL_LPF_RESONANCE, knob(30));
		for (FilterRoute route : {FilterRoute::HIGH_TO_LOW, FilterRoute::LOW_TO_HIGH, FilterRoute::PARALLEL}) {
			synth.filterRoute = route;
			checkOpenFilterKeepsLevel();
		}
	}
}

// A narrow pulse is off centre, which the saturation after the filters would make something else of
TEST(SoundRender, OpenHighPassStillBlocksDC) {
	for (FilterMode mode : kHighPasses) {
		setUpHighPassedNote(mode);
		synth.sources[0].oscType = OscType::SQUARE;
		patched(params::LOCAL_OSC_A_PHASE_WIDTH, 0x50000000);
		for (int32_t saturation : {kOff, 0}) {
			unpatched(params::UNPATCHED_SATURATION, saturation);
			checkOpenFilterKeepsLevel();
		}
	}
}

TEST(SoundRender, OpenLowPassKeepsLevelIntoSaturation) {
	setUpFilteredNote();
	for (FilterMode mode : {FilterMode::TRANSISTOR_12DB, FilterMode::TRANSISTOR_24DB}) {
		synth.lpfMode = mode;
		synth.distortionMode = DistortionMode::SMOOTH;
		unpatched(params::UNPATCHED_SATURATION, 0);
		checkOpenFilterKeepsLevel();
		synth.distortionMode = DistortionMode::LEGACY;
		synth.clippingAmount = 5;
		checkOpenFilterKeepsLevel();
	}
}

// Not only the cutoff brings the filter in. It has something patched to it as well, or the filter would be off
TEST(SoundRender, FiltersComeInForResonanceAndMorph) {
	PatchCableSet& cables = *params_.getPatchCableSet();
	auto addIdleCutoffCable = [&](int32_t p) {
		cables.patchCables[1].setup(PatchSource::Y, p, 0x20000000);
		cables.numPatchCables = 2;
	};
	for (FilterMode mode : {FilterMode::TRANSISTOR_12DB, FilterMode::TRANSISTOR_24DB}) {
		setUpFilteredNote();
		addIdleCutoffCable(params::LOCAL_LPF_FREQ);
		synth.lpfMode = mode;
		patched(params::LOCAL_LPF_RESONANCE, knob(24));
		for (int32_t p : {params::LOCAL_LPF_RESONANCE, params::LOCAL_LPF_MORPH}) {
			patchAftertouchTo(p, 0x20000000);
			checkOpenFilterKeepsLevel();
		}
	}
	for (FilterMode mode : kHighPasses) {
		setUpHighPassedNote(mode);
		addIdleCutoffCable(params::LOCAL_HPF_FREQ);
		patched(params::LOCAL_HPF_RESONANCE, knob(18));
		for (int32_t p : {params::LOCAL_HPF_RESONANCE, params::LOCAL_HPF_MORPH}) {
			patchAftertouchTo(p, 0x20000000);
			checkOpenFilterKeepsLevel();
		}
	}
}

// FM doesn't make up for the ladder's gain, so that has to fade in
TEST(SoundRender, OpenLowPassSwitchedOnInFMDoesNotClick) {
	synth.synthMode = SynthMode::FM;
	setUpFilteredNote();
	patched(params::LOCAL_MODULATOR_0_VOLUME, kOff);
	patched(params::LOCAL_MODULATOR_1_VOLUME, kOff);
	for (FilterMode mode : {FilterMode::TRANSISTOR_12DB, FilterMode::TRANSISTOR_24DB}) {
		const std::vector<int32_t> note =
		    renderNote([&](int32_t block) { synth.lpfMode = block < kHalf ? FilterMode::OFF : mode; });
		CHECK_TRUE(biggestStep(blocks(note, kHalf - 1, kHalf + 20))
		           < kClick * biggestStep(blocks(note, kHalf + 40, 2 * kHalf)));
	}
}

// Each channel its own offset, in renders that end part way through a vector
TEST(SoundRender, OpenHighPassInStereoIsTwoInMono) {
	using namespace deluge::dsp::filter;
	const int32_t open = getFinalParameterValueExp(paramNeutralValues[params::LOCAL_HPF_FREQ],
	                                               multiply_32x32_rshift32(kOff, paramRanges[params::LOCAL_HPF_FREQ]));
	for (FilterMode mode : kHighPasses) {
		FilterSet stereo, left, right;
		std::mt19937 random(1);
		for (int32_t block = 0; block < 400; block++) {
			const bool closing = block >= 350; // The filters themselves take over
			for (FilterSet* filters : {&stereo, &left, &right}) {
				filters->setConfig(0, 0, FilterMode::OFF, 0, closing ? open * 100 : open, 0, mode, 0, 1 << 28,
				                   FilterRoute::HIGH_TO_LOW, false, nullptr, false, !closing);
			}
			const size_t frames = 1 + random() % 64;
			std::vector<q31_t> l(frames), r(frames), both;
			for (size_t i = 0; i < frames; i++) {
				l[i] = (static_cast<int32_t>(random()) >> 7) + 20000000;
				r[i] = (static_cast<int32_t>(random()) >> 8) - 5000000;
				both.push_back(l[i]);
				both.push_back(r[i]);
			}
			stereo.renderLongStereo(both.data(), both.data() + both.size());
			left.renderLong(l.data(), l.data() + frames, frames);
			right.renderLong(r.data(), r.data() + frames, frames);
			for (size_t i = 0; i < frames; i++) {
				// They differ only by when in the render the offset takes its steps
				DOUBLES_EQUAL(l[i], both[2 * i], 100000);
				DOUBLES_EQUAL(r[i], both[2 * i + 1], 100000);
			}
		}
	}
}

namespace {

/// Two sides of noise through a filter, in renders of whatever lengths `frames_next()` gives
template <typename Frames>
std::vector<int32_t> filterNoise(dsp::filter::FilterSet& filters, bool in_stereo, size_t total, int32_t shift,
                                 Frames frames_next) {
	std::mt19937 random(1);
	std::vector<int32_t> all;
	while (all.size() < total) {
		const size_t frames = std::min<size_t>(frames_next(), (total - all.size() + 1) / 2);
		std::vector<q31_t> left, both;
		for (size_t i = 0; i < frames; i++) {
			left.push_back(static_cast<int32_t>(random()) >> shift);
			both.push_back(left.back());
			both.push_back(left.back());
		}
		if (in_stereo) {
			filters.renderLongStereo(both.data(), both.data() + both.size());
			all.insert(all.end(), both.begin(), both.end());
			continue;
		}
		filters.renderLong(left.data(), left.data() + frames, frames);
		for (q31_t sample : left) {
			all.push_back(sample);
			all.push_back(sample);
		}
	}
	return all;
}

struct LadderSetting {
	int32_t frequency;
	int32_t resonance;
	int32_t morph;
};
// Without saturation, with it, for the drive ladder with oversampling, and with the cutoff low, where what's fed back
// weighs the most
constexpr LadderSetting kLadderSettings[] = {{8000000, 0, 0},         {8000000, 30000000, 0},   {8000000, 250000000, 0},
                                             {8000000, 0, 200000000}, {40000000, 400000000, 0}, {200000, 250000000, 0}};
constexpr FilterMode kLadders[] = {FilterMode::TRANSISTOR_12DB, FilterMode::TRANSISTOR_24DB,
                                   FilterMode::TRANSISTOR_24DB_DRIVE};

} // namespace

// The filters share their memory, so a ladder can't count on anything in it from before it was switched to. The quieter
// what was going through the last filter, the less its state looks like the ladder's. And with its morph all the way
// up, what the SVF leaves where the ladder keeps the noise on its cutoff isn't a number
TEST(SoundRender, SwitchingToALadderStartsItAfresh) {
	using namespace deluge::dsp::filter;
	auto configure = [](FilterSet& filters, FilterMode mode, const LadderSetting& s) {
		filters.setConfig(s.frequency, s.resonance, mode, s.morph, 0, 0, FilterMode::OFF, 0, 1 << 28,
		                  FilterRoute::HIGH_TO_LOW, false, nullptr);
	};
	for (FilterMode ladder : kLadders) {
		for (const LadderSetting& setting : kLadderSettings) {
			for (bool in_stereo : {false, true}) {
				for (FilterMode before : {FilterMode::SVF_BAND, FilterMode::SVF_NOTCH}) {
					for (int32_t shift : {4, 14, 20}) {
						for (auto [moment, morph] : {std::pair{1, 0}, {333, 0}, {50, (1 << 29) - 1}}) {
							FilterSet switched, fresh;
							configure(switched, before, {8000000, 150000000, morph});
							filterNoise(switched, in_stereo, moment * 2, shift, [] { return 20; });
							configure(switched, ladder, setting);
							configure(fresh, ladder, setting);
							auto short_renders = [] { return 20; };
							const std::vector<int32_t> got = filterNoise(switched, in_stereo, 6000, 5, short_renders);
							const std::vector<int32_t> expected = filterNoise(fresh, in_stereo, 6000, 5, short_renders);
							const double ratio =
							    power(std::span{got}.last(2000)) / power(std::span{expected}.last(2000));
							CHECK_TRUE(ratio > 0.8 && ratio < 1.25);
						}
					}
				}
			}
		}
	}
}

// A ladder has a few ways of running, going by the length of the render and whether it's stereo. Each has to pick up
// where the last left off, so a note cut up at random comes out as it does in even renders
TEST(SoundRender, LaddersAreTheSameWhateverTheRenderLength) {
	using namespace deluge::dsp::filter;
	for (FilterMode mode : {FilterMode::TRANSISTOR_12DB, FilterMode::TRANSISTOR_24DB, FilterMode::TRANSISTOR_24DB_DRIVE,
	                        FilterMode::HPLADDER}) {
		for (const LadderSetting& s : kLadderSettings) {
			auto render = [&](bool in_stereo, auto frames) {
				const bool high = mode == FilterMode::HPLADDER;
				FilterSet filters;
				filters.setConfig(s.frequency, s.resonance, high ? FilterMode::OFF : mode, s.morph, s.frequency,
				                  s.resonance, high ? mode : FilterMode::OFF, s.morph, 1 << 28,
				                  FilterRoute::HIGH_TO_LOW, false, nullptr);
				return filterNoise(filters, in_stereo, 8000, 5, frames);
			};
			const std::vector<int32_t> even = render(false, [] { return 16; });
			std::mt19937 random(2);
			auto uneven = [&](size_t longest) { return [&random, longest] { return 1 + random() % longest; }; };
			// Up to 3 frames at a time, most of what's heard is how each render starts
			for (auto [in_stereo, longest] : {std::pair{false, 128}, {true, 128}, {false, 3}, {true, 3}}) {
				const std::vector<int32_t> cut_up = render(in_stereo, uneven(longest));
				std::vector<int32_t> difference(even.size());
				std::ranges::transform(even, cut_up, difference.begin(), std::minus{});
				// The noise on the lowpass ladders' cutoff makes for some, most of all with a lot of resonance
				const double most = mode == FilterMode::HPLADDER ? 0.001 : 0.25;
				CHECK_TRUE(power(difference) < most * most * power(even));
			}
		}
	}
}

// With no resonance at all the cold ladders have a loop of their own. Turning it up a touch mustn't change the sound
TEST(SoundRender, LaddersSoundTheSameWithoutResonanceAsWithHardlyAny) {
	using namespace deluge::dsp::filter;
	for (FilterMode mode : {FilterMode::TRANSISTOR_12DB, FilterMode::TRANSISTOR_24DB}) {
		for (int32_t frequency : {200000, 8000000, 40000000}) {
			for (bool in_stereo : {false, true}) {
				for (size_t frames : {1, 7, 16, 128}) {
					auto render = [&](int32_t resonance) {
						FilterSet filters;
						filters.setConfig(frequency, resonance, mode, 0, 0, 0, FilterMode::OFF, 0, 1 << 28,
						                  FilterRoute::HIGH_TO_LOW, false, nullptr);
						return filterNoise(filters, in_stereo, 8000, 5, [frames] { return frames; });
					};
					const std::vector<int32_t> without = render(0);
					const std::vector<int32_t> with = render(100000);
					std::vector<int32_t> difference(without.size());
					std::ranges::transform(without, with, difference.begin(), std::minus{});
					// The noise on the cutoff makes for some
					CHECK_TRUE(power(without) > 0);
					CHECK_TRUE(power(difference) < 0.05 * 0.05 * power(without));
				}
			}
		}
	}
}

// With enough resonance the drive ladder sounds by itself, but only once something has gone through it
TEST(SoundRender, DriveLadderIsSilentUntilSomethingPlays) {
	using namespace deluge::dsp::filter;
	for (int32_t frequency : {8000000, 14000000, 20000000, 40000000}) {
		for (int32_t resonance : {250000000, 400000000, 536870896}) {
			for (bool in_stereo : {false, true}) {
				for (size_t frames : {16, 128}) {
					FilterSet filters;
					filters.setConfig(frequency, resonance, FilterMode::TRANSISTOR_24DB_DRIVE, 0, 0, 0, FilterMode::OFF,
					                  0, 1 << 28, FilterRoute::HIGH_TO_LOW, false, nullptr);
					for (size_t done = 0; done < 20000; done += frames) {
						std::vector<q31_t> samples(frames * (in_stereo ? 2 : 1), 0);
						if (in_stereo) {
							filters.renderLongStereo(samples.data(), samples.data() + samples.size());
						}
						else {
							filters.renderLong(samples.data(), samples.data() + samples.size(), frames);
						}
						CHECK_TRUE(std::ranges::all_of(samples, [](q31_t sample) { return std::abs(sample) < 1000; }));
					}
				}
			}
		}
	}
}

// A mono voice is added to a mono sound four samples at a time, and to a stereo one singly. Something patched to the
// pan makes the sound stereo, here without moving it
TEST(SoundRender, MonoVoiceIsTheSameInMonoAndStereo) {
	setUpFilteredNote();
	synth.lpfMode = FilterMode::OFF;
	PatchCableSet& cables = *params_.getPatchCableSet();
	cables.patchCables[0].setup(PatchSource::Y, params::LOCAL_VOLUME, 0x3FFFFFFF);
	cables.patchCables[1].setup(PatchSource::AFTERTOUCH, params::LOCAL_PAN, 0x20000000);
	auto render = [&](int32_t num_cables) {
		cables.numPatchCables = num_cables;
		return renderNote([&](int32_t block) { // Its level goes up and down
			const int32_t phase = block % 32;
			for (auto& voice : synth.voices()) {
				voice->expressionEventImmediate(synth, -(phase < 16 ? phase : 32 - phase) * 0x07000000,
				                                util::to_underlying(PatchSource::Y));
			}
		});
	};
	const std::vector<int32_t> mono = render(1);
	const std::vector<int32_t> stereo = render(2);
	CHECK_TRUE(power(mono) > 1e6);
	std::vector<int32_t> difference(mono.size());
	std::ranges::transform(mono, stereo, difference.begin(), std::minus{});
	CHECK_TRUE(power(difference) < 1e-10 * power(mono)); // 100 dB down
}

// A render goes by a note of what the params have on, so whichever way one of them changes has to reach the next render
TEST(SoundRender, EffectsFollowTheirParams) {
	setUpFilteredNote();
	const std::array<std::tuple<int32_t, EffectStage, int32_t, int32_t>, 6> cases{{
	    {params::UNPATCHED_BITCRUSHING, EffectStage::DISTORTION, kOff, 0},
	    {params::UNPATCHED_SAMPLE_RATE_REDUCTION, EffectStage::DISTORTION, kOff, 0},
	    {params::UNPATCHED_BASS, EffectStage::EQ, 0, 0x30000000},
	    {params::UNPATCHED_TREBLE, EffectStage::EQ, 0, -0x30000000},
	    {params::UNPATCHED_SATURATION, EffectStage::SATURATION, kOff, 0},
	    {params::UNPATCHED_COMPRESSOR_THRESHOLD, EffectStage::COMPRESSOR, 0, 0x40000000},
	}};
	for (auto [p, stage, off, on] : cases) {
		unpatched(p, off);
	}
	UnpatchedParamSet* set = params_.getUnpatchedParamSet();
	std::array<char, MODEL_STACK_MAX_SIZE> memory{};
	ModelStackWithParamCollection* stack = instruments.stack(memory)
	                                           ->addTimelineCounter(instruments.synth_clip)
	                                           ->addOtherTwoThingsButNoNoteRow(&synth, &params_)
	                                           ->addParamCollection(set, params_.getUnpatchedParamSetSummary());
	for (auto [p, stage, off, on] : cases) {
		AutoParam& param = set->params[p];
		auto turn = [&](int32_t value) { // As a knob does, which doesn't announce it to every collection
			const uint32_t epoch = parameter_value_epoch;
			param.setCurrentValueWithNoReversionOrRecording(stack->addAutoParam(p, &param), value);
			CHECK_EQUAL(epoch, parameter_value_epoch);
		};
		renderNote([&](int32_t block) {
			if (block > 0) {
				CHECK_EQUAL((block - 1) % 4 == 2, synth.effectsLastTime.has(stage));
			}
			if (block % 4 == 2) {
				turn(on);
			}
			else if (block % 4 == 3) {
				turn(off);
			}
		});

		// And as playback of its automation does, which doesn't either
		turn(on);
		CHECK_TRUE(param.setNodeAtPos(0, off, false) >= 0);
		CHECK_TRUE(param.setNodeAtPos(48, on, false) >= 0);
		set->paramHasAutomationNow(params_.getUnpatchedParamSetSummary(), p);
		bool expected = false;
		renderNote([&](int32_t block) {
			if (block > 0) {
				CHECK_EQUAL(expected, synth.effectsLastTime.has(stage));
			}
			const uint32_t epoch = parameter_value_epoch;
			expected = block % 5 == 3;
			set->grabValuesFromPos(expected ? 50 : 10, stack);
			CHECK_EQUAL(epoch, parameter_value_epoch);
		});
		param.deleteAutomationBasicForSetup();
		set->paramHasNoAutomationNow(stack, p);
		unpatched(p, off);
	}
}

TEST(SoundRender, FiltersAndPanFollowTheirParams) {
	setUpFilteredNote();
	params_.getPatchCableSet()->numPatchCables = 0;
	synth.hpfMode = FilterMode::HPLADDER;
	synth.sources[0].oscType = OscType::SAW;
	PatchedParamSet* set = params_.getPatchedParamSet();
	std::array<char, MODEL_STACK_MAX_SIZE> memory{};
	ModelStackWithParamCollection* stack = instruments.stack(memory)
	                                           ->addTimelineCounter(instruments.synth_clip)
	                                           ->addOtherTwoThingsButNoNoteRow(&synth, &params_)
	                                           ->addParamCollection(set, params_.getPatchedParamSetSummary());
	const std::array<std::tuple<int32_t, int32_t, int32_t>, 5> cases{{
	    {params::LOCAL_LPF_FREQ, std::numeric_limits<int32_t>::max(), -0x40000000},
	    {params::LOCAL_LPF_MORPH, kOff, 0x40000000},
	    {params::LOCAL_HPF_FREQ, kOff, 0x20000000},
	    {params::LOCAL_HPF_MORPH, kOff, 0x40000000},
	    {params::LOCAL_PAN, 0, 0x40000000}, // To the right, and it's the left that's looked at
	}};
	for (auto [p, off, on] : cases) {
		patched(p, off);
	}
	const std::vector<int32_t> plain = renderNote([](int32_t) {});
	for (auto [p, off, on] : cases) {
		AutoParam& param = set->params[p];
		const std::vector<int32_t> turned = renderNote([&](int32_t block) {
			if (block == kHalf) {
				const uint32_t epoch = parameter_value_epoch;
				param.setCurrentValueWithNoReversionOrRecording(stack->addAutoParam(p, &param), on);
				CHECK_EQUAL(epoch, parameter_value_epoch);
			}
		});
		std::vector<int32_t> difference(plain.size());
		std::ranges::transform(plain, turned, difference.begin(), std::minus{});
		DOUBLES_EQUAL(0, power(blocks(difference, 0, kHalf)), 0);
		CHECK_TRUE(power(blocks(difference, kHalf + 40, 2 * kHalf)) > 1e-5 * power(plain));
		patched(p, off);
	}
}

// Which sources and noise are on is worked out once for all a sound's voices. One that's only off for now, by its
// automation, keeps the note going, and one that's turned off doesn't
TEST(SoundRender, VoicesFollowTheVolumes) {
	setUpFilteredNote();
	PatchedParamSet* set = params_.getPatchedParamSet();
	std::array<char, MODEL_STACK_MAX_SIZE> memory{};
	ModelStackWithParamCollection* stack = instruments.stack(memory)
	                                           ->addTimelineCounter(instruments.synth_clip)
	                                           ->addOtherTwoThingsButNoNoteRow(&synth, &params_)
	                                           ->addParamCollection(set, params_.getPatchedParamSetSummary());
	constexpr int32_t kOn = 0x40000000;
	const std::array volumes{params::LOCAL_OSC_A_VOLUME, params::LOCAL_OSC_B_VOLUME, params::LOCAL_NOISE_VOLUME};
	for (int32_t p : volumes) {
		patched(p, kOff);
	}
	for (int32_t p : volumes) {
		AutoParam& param = set->params[p];
		patched(p, kOn);
		const std::vector<int32_t> turned = renderNote([&](int32_t block) {
			if (block == kHalf) {
				param.setCurrentValueWithNoReversionOrRecording(stack->addAutoParam(p, &param), kOff);
			}
			CHECK_EQUAL(0, synth.volumesOn); // It's for the voices' use only
		});
		CHECK_TRUE(power(blocks(turned, 0, kHalf)) > 1e6);
		DOUBLES_EQUAL(0, power(blocks(turned, 2 * kHalf - 40, 2 * kHalf)), 0);

		patched(p, kOn);
		CHECK_TRUE(param.setNodeAtPos(0, kOff, false) >= 0);
		CHECK_TRUE(param.setNodeAtPos(48, kOn, false) >= 0);
		set->paramHasAutomationNow(params_.getPatchedParamSetSummary(), p);
		const std::vector<int32_t> automated = renderNote([&](int32_t block) {
			set->grabValuesFromPos(block / 100 % 2 == 0 ? 50 : 10, stack);
			synth.recalculatePatchingToParam(p, &params_);
			CHECK_EQUAL(1, synth.numActiveVoices());
		});
		CHECK_TRUE(power(blocks(automated, 0, 100)) > 1e6);
		CHECK_TRUE(power(blocks(automated, 140, 200)) < 1e-6 * power(blocks(automated, 0, 100)));
		CHECK_TRUE(power(blocks(automated, 240, 300)) > 1e6);
		param.deleteAutomationBasicForSetup();
		set->paramHasNoAutomationNow(stack, p);
		patched(p, kOff);
	}
}

// When a sample ends so does its note, unless there's something else to play. Another source that's only off for now,
// as its volume is automated, is something else
TEST(SoundRender, NoteOutlastsItsSampleForAutomatedNoise) {
	setUpFilteredNote();
	PatchedParamSet* set = params_.getPatchedParamSet();
	std::array<char, MODEL_STACK_MAX_SIZE> memory{};
	ModelStackWithParamCollection* stack = instruments.stack(memory)
	                                           ->addTimelineCounter(instruments.synth_clip)
	                                           ->addOtherTwoThingsButNoNoteRow(&synth, &params_)
	                                           ->addParamCollection(set, params_.getPatchedParamSetSummary());
	constexpr int32_t p = params::LOCAL_NOISE_VOLUME;
	patched(p, kOff);

	auto render = [&](bool noise_returns) {
		Sample sample;
		sample.numChannels = 1;
		sample.byteDepth = 2;
		Source& source = synth.sources[0];
		size_t voices = 0;
		const std::vector<int32_t> out = renderNote([&](int32_t block) {
			if (block == 100) { // The sine turns into a sample that's to start late, after its end
				source.oscType = OscType::SAMPLE;
				source.repeatMode = SampleRepeatMode::CUT;
				AudioFileHolder* holder = source.getOrCreateFirstRange()->getAudioFileHolder();
				holder->audioFile = &sample;
				Voice& voice = *synth.voices().front();
				voice.guides[0].audioFileHolder = holder;
				voice.guides[0].playDirection = 1;
				voice.guides[0].startPlaybackAtByte = voice.guides[0].endPlaybackAtByte = 0;
				voice.guides[0].sequenceSyncLengthTicks = 0;
				VoiceSample* voice_sample = AudioEngine::solicitVoiceSample();
				voice_sample->pendingSamplesLate = 1;
				voice.unisonParts[0].sources[0].voiceSample = voice_sample;
			}
			if (noise_returns) {
				set->grabValuesFromPos(block < kHalf ? 10 : 50, stack);
			}
			voices = synth.numActiveVoices();
		});
		source.ranges.getElement(0)->getAudioFileHolder()->audioFile = nullptr;
		source.oscType = OscType::SINE;
		CHECK_TRUE(power(blocks(out, 0, 100)) > 1e6);
		DOUBLES_EQUAL(0, power(blocks(out, kHalf - 100, kHalf)), 0); // The sample's over
		return std::pair{voices, power(blocks(out, kHalf + 50, 2 * kHalf))};
	};

	CHECK_EQUAL(0, render(false).first);

	CHECK_TRUE(set->params[p].setNodeAtPos(0, kOff, false) >= 0);
	CHECK_TRUE(set->params[p].setNodeAtPos(48, 0x40000000, false) >= 0);
	set->paramHasAutomationNow(params_.getPatchedParamSetSummary(), p);
	const auto [voices, noise_power] = render(true);
	CHECK_EQUAL(1, voices);
	CHECK_TRUE(noise_power > 1e6);
}

// One that goes off is put away in the next render, and leaves nothing for when it comes back
TEST(SoundRender, EffectsArePutAwayOnce) {
	setUpFilteredNote();
	unpatched(params::UNPATCHED_COMPRESSOR_THRESHOLD, 0x60000000);
	unpatched(params::UNPATCHED_SAMPLE_RATE_REDUCTION, 0);
	renderNote([&](int32_t block) {
		if (block == kHalf) {
			CHECK_TRUE(synth.compressor.getThreshold() > 0);
			CHECK_TRUE(synth.sampleRateReductionOnLastTime);
			unpatched(params::UNPATCHED_COMPRESSOR_THRESHOLD, 0);
			unpatched(params::UNPATCHED_SAMPLE_RATE_REDUCTION, kOff);
		}
		else if (block == kHalf + 1) {
			CHECK_EQUAL(0, synth.compressor.getThreshold());
			// It compresses as one that's never been on
			auto compressed = [](RMSFeedbackCompressor compressor) {
				compressor.setThreshold(0x7FFFFFFF);
				std::array<StereoSample, kBlock> buffer{};
				buffer.fill(StereoSample::fromMono(1 << 24));
				compressor.renderVolNeutral(buffer, 1 << 27);
				return buffer.back().l;
			};
			RMSFeedbackCompressor fresh = synth.compressor;
			fresh.reset();
			LONGS_EQUAL(compressed(fresh), compressed(synth.compressor));
			CHECK_FALSE(synth.sampleRateReductionOnLastTime);
			CHECK_FALSE(synth.effectsLastTime.any());
		}
	});
}

TEST(SoundRender, SaturationStartsAgainAtItsNewDrive) {
	setUpFilteredNote();
	synth.distortionMode = DistortionMode::SMOOTH;
	unpatched(params::UNPATCHED_SATURATION, 0x60000000);
	renderNote([&](int32_t block) {
		if (block == kHalf) {
			unpatched(params::UNPATCHED_SATURATION, kOff);
		}
		else if (block == kHalf + 5) {
			unpatched(params::UNPATCHED_SATURATION, -0x40000000);
		}
		else if (block == kHalf + 6) {
			CHECK_TRUE(synth.saturationRamp.from() == synth.saturationRamp.to());
		}
	});
}

// What has cables to it is noted as the patching is set up, rather than looked for each time
TEST(SoundRender, PatchedParamsAreNoted) {
	PatchCableSet& cables = *params_.getPatchCableSet();
	auto check = [](PatchCableSet& set) {
		for (int32_t p = 0; p < params::kNumParams; p++) {
			CHECK_EQUAL(set.getDestinationForParam(p) != nullptr, set.doesParamHaveSomethingPatchedToIt(p));
		}
	};
	for (int32_t num : {0, 1, 2, 3}) {
		cables.patchCables[0].setup(PatchSource::AFTERTOUCH, params::LOCAL_LPF_FREQ, 0x10000000);
		cables.patchCables[1].setup(PatchSource::LFO_GLOBAL_1, params::GLOBAL_VOLUME_POST_FX, 0x10000000);
		cables.patchCables[2].setup(PatchSource::Y, params::LOCAL_PAN, 0x10000000);
		cables.numPatchCables = num;
		synth.setupPatchingForAllParamManagers(instruments.song);
		check(cables);
		CHECK_EQUAL(num > 0, cables.doesParamHaveSomethingPatchedToIt(params::LOCAL_LPF_FREQ));
		ParamManagerForTimeline copy;
		CHECK_TRUE(copy.cloneParamCollectionsFrom(&params_, false) == Error::NONE);
		check(*copy.getPatchCableSet());
	}
}
