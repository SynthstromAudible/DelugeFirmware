// A note-off reaching each of a voice's envelopes.
#include "instruments.h"
#include "model/voice/voice.h"
#include "processing/engines/audio_engine.h"
#include "util/functions.h"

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

// With its release at maximum, an envelope other than the volume's holds its level while the note fades
TEST(VoiceNoteOffTests, MaximumReleaseHoldsAllButTheVolumeEnvelope) {
	Voice& voice = playAndRelease(50);
	CHECK(voice.envelopes[0].state == EnvelopeStage::RELEASE);
	for (int32_t e = 1; e < kNumEnvelopes; e++) {
		CHECK(voice.envelopes[e].state < EnvelopeStage::RELEASE);
	}
}
