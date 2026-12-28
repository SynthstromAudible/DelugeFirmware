// A note-off reaching each of a voice's envelopes.
#include "instruments.h"
#include "model/voice/voice.h"
#include "processing/engines/audio_engine.h"
#include "util/functions.h"
#include <algorithm>
#include <array>

TEST_GROUP(VoiceNoteOffTests) {
	Instruments instruments;
	SoundInstrument& synth = *instruments.synth;
	ParamManagerForTimeline& params_ = instruments.synth_clip->paramManager;
	std::array<char, MODEL_STACK_MAX_SIZE> memory{};

	void teardown() override {
		synth.killAllVoices();
		AudioEngine::VoicePool::get().clear(); // Its storage is made with its first voice, and kept
	}

	// Plays and lets go of a note with every envelope's sustain up and release knob at `release`
	Voice& playAndRelease(int32_t release) {
		for (int32_t e = 0; e < kNumEnvelopes; e++) {
			set(params::LOCAL_ENV_0_SUSTAIN + e, 50);
			set(params::LOCAL_ENV_0_RELEASE + e, release);
		}
		synth.setupPatchingForAllParamManagers(instruments.song);
		ModelStackWithSoundFlags* stack = instruments.stack(memory)
		                                      ->addTimelineCounter(instruments.synth_clip)
		                                      ->addOtherTwoThingsButNoNoteRow(&synth, &params_)
		                                      ->addSoundFlags();
		std::array<int16_t, kNumExpressionDimensions> mpe{};
		synth.noteOnPostArpeggiator(stack, 57, 57, 100, mpe.data(), 0, 0, 0);
		CHECK_TRUE(synth.hasActiveVoices());
		Voice& voice = *synth.voices().front();
		voice.noteOff(stack);
		return voice;
	}
	void set(int32_t p, int32_t knob) {
		params_.getPatchedParamSet()->params[p].setCurrentValueBasicForSetup(getParamFromUserValue(p, knob));
	}
};

TEST(VoiceNoteOffTests, ReleasesEveryEnvelope) {
	Voice& voice = playAndRelease(20);
	for (int32_t e = 0; e < kNumEnvelopes; e++) {
		CHECK(voice.envelopes[e].state == EnvelopeStage::RELEASE);
	}
}

// The slowest release is still a release
TEST(VoiceNoteOffTests, ReleasesEveryEnvelopeAtMaximumRelease) {
	Voice& voice = playAndRelease(50);
	for (int32_t e = 0; e < kNumEnvelopes; e++) {
		CHECK(voice.envelopes[e].state == EnvelopeStage::RELEASE);
	}
}

// With the sustain pedal down, a note played again ends the voice the pedal was holding for it, as a note retriggered
// without the pedal ends at the next: a row's notes sequenced a step apart, or its audition pad pressed over them,
// don't stack up voices of one note until the voice limit. Another note's voice, held too, rings on.
TEST(VoiceNoteOffTests, ANoteTheSustainPedalHoldsEndsAsItPlaysAgain) {
	for (int32_t e = 0; e < kNumEnvelopes; e++) {
		set(params::LOCAL_ENV_0_SUSTAIN + e, 50);
		set(params::LOCAL_ENV_0_RELEASE + e, 20);
	}
	synth.setupPatchingForAllParamManagers(instruments.song);
	ModelStackWithSoundFlags* stack = instruments.stack(memory)
	                                      ->addTimelineCounter(instruments.synth_clip)
	                                      ->addOtherTwoThingsButNoNoteRow(&synth, &params_)
	                                      ->addSoundFlags();
	std::array<int16_t, kNumExpressionDimensions> mpe{};
	auto strike = [&](int32_t note) {
		synth.noteOnPostArpeggiator(stack, note, note, 100, mpe.data(), 0, 0, 0);
		synth.noteOffPostArpeggiator(stack, note);
	};
	// The voices still sounding as the note was played, not releasing
	auto sounding = [&](int32_t note) {
		return std::ranges::count_if(synth.voices(), [&](auto const& voice) {
			return voice->noteCodeAfterArpeggiation == note && voice->envelopes[0].state < EnvelopeStage::RELEASE;
		});
	};

	synth.sustainPedalDown = true;
	strike(57);
	strike(60);
	strike(57);
	strike(57);
	synth.sustainPedalDown = false;
	CHECK_EQUAL(1, sounding(57));
	CHECK_EQUAL(1, sounding(60));
}
