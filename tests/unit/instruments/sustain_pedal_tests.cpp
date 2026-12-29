// The sustain pedal: CC 64 from MIDI input as it reaches each kind of instrument, and the notes it holds a synth's
// voices on for. What it does to recording is in note_recording_tests.cpp, and the triplets button's latch, which is
// the same pedal, in triplets_button_tests.cpp.
#include "firmware_host.h"
#include "gui/ui/ui.h"
#include "gui/views/instrument_clip_view.h"
#include "gui/views/view.h"
#include "heard_notes.h"
#include "instruments.h"
#include "model/voice/voice.h"
#include "modulation/midi/midi_param.h"
#include "modulation/midi/midi_param_collection.h"
#include "processing/engines/audio_engine.h"
#include "song_files.h"
#include "util/functions.h"
#include <algorithm>
#include <array>

namespace {
constexpr uint8_t kPedal = 64;
// The synth's own MIDI input channel
constexpr uint8_t kOwnChannel = 3;
// MIDI Follow's channel A
constexpr uint8_t kFollowChannel = 5;
} // namespace

TEST_GROUP(SustainPedalTests) {
	Instruments world;
	SoundInstrument& synth = *world.synth;
	std::array<char, MODEL_STACK_MAX_SIZE> memory{};

	// A UI is shown, as one always is: the pedal shows on the triplets button's LED when it latches the sustain
	void setup() override {
		synth.midiInput.channelOrZone = kOwnChannel;
		setRootUILowLevel(&instrumentClipView);
	}
	void teardown() override {
		firmware_host::showNoUI();
		synth.killAllVoices();
		AudioEngine::VoicePool::get().clear(); // Its storage is made with its first voice, and kept
	}

	void pedal(uint8_t value, uint8_t channel = kOwnChannel) {
		world.cc(kPedal, value, channel);
	}

	// Every envelope's sustain up and its release short, so a voice sounds while its note is on, then releases
	ModelStackWithSoundFlags* sustaining() {
		ParamManagerForTimeline& params = world.synth_clip->paramManager;
		for (int32_t e = 0; e < kNumEnvelopes; e++) {
			for (auto [p, knob] :
			     {std::pair{params::LOCAL_ENV_0_SUSTAIN + e, 50}, {params::LOCAL_ENV_0_RELEASE + e, 20}}) {
				params.getPatchedParamSet()->params[p].setCurrentValueBasicForSetup(getParamFromUserValue(p, knob));
			}
		}
		synth.setupPatchingForAllParamManagers(world.song);
		return world.stack(memory)
		    ->addTimelineCounter(world.synth_clip)
		    ->addOtherTwoThingsButNoNoteRow(&synth, &params)
		    ->addSoundFlags();
	}
	void noteOn(ModelStackWithSoundFlags * stack, int32_t note) {
		std::array<int16_t, kNumExpressionDimensions> mpe{};
		synth.noteOnPostArpeggiator(stack, note, note, 100, mpe.data(), 0, 0, 0);
	}
	// The voices of a note still sounding as it was played, and those releasing
	[[nodiscard]] int32_t sounding(int32_t note) const {
		return std::ranges::count_if(synth.voices(), [&](auto const& voice) {
			return voice->noteCodeAfterArpeggiation == note && voice->envelopes[0].state < EnvelopeStage::RELEASE;
		});
	}
	[[nodiscard]] int32_t releasing(int32_t note) const {
		return std::ranges::count_if(synth.voices(), [&](auto const& voice) {
			return voice->noteCodeAfterArpeggiation == note && voice->envelopes[0].state == EnvelopeStage::RELEASE;
		});
	}
	void addNote(int32_t note, int32_t pos, int32_t length) const {
		std::array<char, MODEL_STACK_MAX_SIZE> stack_memory{};
		NoteRow* row = world.synth_clip->noteRows.insertNoteRowAtY(note);
		CHECK(row != nullptr);
		CHECK(row->attemptNoteAdd(
		          pos, length, 100, kNumProbabilityValues, Iterance{}, 0,
		          world.stack(stack_memory)->addTimelineCounter(world.synth_clip)->addNoteRow(note, row), nullptr)
		      != 0);
	}
};

// A CC 64 of 64 or more on the synth's channel puts its pedal down, and one below 64 lets it go, as a sustain pedal's
// switch does.
TEST(SustainPedalTests, TheSynthsPedalIsDownFrom64AndUpBelow) {
	CHECK_FALSE(synth.sustainPedalDown);
	pedal(63);
	CHECK_FALSE(synth.sustainPedalDown);
	pedal(64);
	CHECK_TRUE(synth.sustainPedalDown);
	pedal(127);
	CHECK_TRUE(synth.sustainPedalDown);
	pedal(63);
	CHECK_FALSE(synth.sustainPedalDown);
	pedal(127);
	pedal(0);
	CHECK_FALSE(synth.sustainPedalDown);
}

// A pedal on another channel is another instrument's.
TEST(SustainPedalTests, APedalOnAnotherChannelIsntTheSynths) {
	pedal(127, kOwnChannel + 1);
	CHECK_FALSE(synth.sustainPedalDown);
}

// MIDI Follow passes the pedal to the current clip's synth, as it passes the mod wheel.
TEST(SustainPedalTests, MidiFollowPassesThePedalToTheCurrentClipsSynth) {
	world.follow(kFollowA, kFollowChannel);
	world.song->setCurrentClip(world.synth_clip);
	pedal(127, kFollowChannel);
	CHECK_TRUE(synth.sustainPedalDown);
	pedal(0, kFollowChannel);
	CHECK_FALSE(synth.sustainPedalDown);
	world.song->setCurrentClip(nullptr);
}

// A kit takes no pedal: its drums' notes end as their pads or keys are let go, as a drum's do.
TEST(SustainPedalTests, AKitTakesNoPedal) {
	world.follow(kFollowA, kFollowChannel);
	world.song->setCurrentClip(world.kit_clip);
	pedal(127, kFollowChannel);
	CHECK_FALSE(world.drum->sustainPedalDown);
	CHECK_FALSE(synth.sustainPedalDown);
	world.song->setCurrentClip(nullptr);
}

// A MIDI clip takes CC 64 as one of its CCs, to send on, not as a pedal of the Deluge's.
TEST(SustainPedalTests, AMidiClipTakesThePedalAsItsCC64) {
	InstrumentClip* clip = world.addMidiClip();
	static_cast<MIDIInstrument*>(clip->output)->midiInput.channelOrZone = kOwnChannel + 1;
	pedal(127, kOwnChannel + 1);
	MIDIParam* cc = clip->paramManager.getMIDIParamCollection()->params.getParamFromCC(kPedal);
	CHECK(cc != nullptr);
	LONGS_EQUAL((127 - 64) << 25, cc->param.getCurrentValue());
	CHECK_FALSE(synth.sustainPedalDown);
}

// A CC 64 learned to one of the synth's knobs turns the knob, and is the synth's pedal as well.
TEST(SustainPedalTests, ACC64LearnedToAKnobTurnsItAndIsThePedalToo) {
	world.learn(synth, kPedal, params::LOCAL_LPF_FREQ, false, kOwnChannel);
	const int32_t before = world.ofSynth(params::LOCAL_LPF_FREQ);
	pedal(127);
	CHECK(world.ofSynth(params::LOCAL_LPF_FREQ) != before);
	CHECK_TRUE(synth.sustainPedalDown);
}

// A note let go of while the pedal is down sounds on, as long as the pedal stays down. The pedal's release ends it
// with its envelopes' release, as its own note-off would have: it isn't cut off. A note whose key is still held as the
// pedal is released sounds on.
TEST(SustainPedalTests, ThePedalHoldsANoteOnPastItsNoteOffUntilItsRelease) {
	ModelStackWithSoundFlags* stack = sustaining();
	pedal(127);
	noteOn(stack, 57);
	synth.noteOffPostArpeggiator(stack, 57);
	noteOn(stack, 60);
	LONGS_EQUAL(1, sounding(57));
	pedal(0);
	LONGS_EQUAL(0, sounding(57));
	LONGS_EQUAL(1, releasing(57));
	LONGS_EQUAL(1, sounding(60));
}

// The pedal holds on the notes the sequencer plays too: a note's sequenced end doesn't end it while the pedal is down,
// the pedal's release does. Once the pedal is up, a note ends where it's sequenced to.
TEST(SustainPedalTests, ThePedalHoldsOnTheNotesTheSequencerPlays) {
	sustaining();
	addNote(60, 0, 12);
	addNote(64, 48, 12);
	heard_notes::Listener listener({{"", &synth}});
	world.song->setCurrentClip(world.synth_clip); // Playback starts from the clip shown, whose mod controls are shown
	deluge::gui::view.setActiveModControllableTimelineCounter(world.synth_clip);
	{
		heard_notes::Playing playing(world, world.synth_clip, listener);
		pedal(127);
		playing.play(24);
		pedal(0);
		playing.play(48);
	}
	deluge::gui::view.setActiveModControllableTimelineCounter(nullptr);
	world.song->setCurrentClip(nullptr);
	LONGS_EQUAL(2, listener.heard.size());
	DOUBLES_EQUAL(24, listener.heard[0].off, 0.5);
	DOUBLES_EQUAL(60, listener.heard[1].off, 0.5);
}

// The pedal is the synth's, not its clip's: it stays down as the synth's clip changes, and holds the notes it plays
// from the new clip.
TEST(SustainPedalTests, ThePedalStaysDownAsTheSynthsClipChanges) {
	pedal(127);
	InstrumentClip* other = world.addSynthClip();
	synth.setActiveClip(world.stack(memory)->addTimelineCounter(other), PgmChangeSend::NEVER);
	CHECK_TRUE(synth.sustainPedalDown);
	pedal(0);
	CHECK_FALSE(synth.sustainPedalDown);
}

// Cutting the synth's sound, as the firmware does as a song is swapped or an instrument replaced, lets the pedal go.
TEST(SustainPedalTests, CuttingTheSynthsSoundLetsThePedalGo) {
	pedal(127);
	synth.cutAllSound();
	CHECK_FALSE(synth.sustainPedalDown);
}

// The pedal isn't saved with the song: loaded, its synth's pedal is up, whatever it was as the song was saved.
TEST(SustainPedalTests, ThePedalIsntSavedWithTheSong) {
	pedal(127);
	std::string text = save(*world.song);
	Song* loaded = load(text);
	SoundInstrument* loaded_synth = nullptr;
	for (Output* output = loaded->firstOutput; output != nullptr; output = output->next) {
		if (output->type == OutputType::SYNTH) {
			loaded_synth = static_cast<SoundInstrument*>(output);
		}
	}
	CHECK(loaded_synth != nullptr);
	CHECK_FALSE(loaded_synth->sustainPedalDown);
	loaded->~Song();
	delugeDealloc(loaded);
}
