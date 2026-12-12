// MIDI input reaching the firmware's own instruments. Everything from PlaybackHandler::midiCCReceived() and
// pitchBendReceived() to the parameter is the firmware's: the dispatch, each instrument's way of passing the message
// on (SoundInstrument, Kit and its SoundDrums, AudioOutput), the learned-knob handlers and MIDI Follow.
#include "CppUTest/TestHarness.h"
#include "firmware_host.h"
#include "gui/menu_item/horizontal_menu.h"
#include "gui/menu_item/patch_cable_strength/fixed.h"
#include "gui/menu_item/patch_cable_strength/regular.h"
#include "gui/menu_item/source_selection/regular.h"
#include "gui/ui/sound_editor.h"
#include "gui/ui/ui.h"
#include "gui/views/automation_view.h"
#include "gui/views/instrument_clip_view.h"
#include "gui/views/view.h"
#include "hid/button.h"
#include "instruments.h"
#include "model/settings/runtime_feature_settings.h"
#include "storage/flash_storage.h"

TEST_GROUP(InstrumentInputTests){};

// A CC learned to a synth's knob reaches it through the synth's own forwarding
// (SoundInstrument::offerReceivedCCToLearnedParams()).
TEST(InstrumentInputTests, ASynthPassesALearnedCCToItsSound) {
	Instruments world;
	world.learn(*world.synth, 20, params::LOCAL_LPF_FREQ);
	const int32_t before = world.ofSynth(params::LOCAL_LPF_FREQ);
	world.cc(20, 100);
	const int32_t turned = world.ofSynth(params::LOCAL_LPF_FREQ);
	CHECK(turned != before);
	world.cc(20, 64);
	LONGS_EQUAL(0, world.ofSynth(params::LOCAL_LPF_FREQ));
	// Another CC, or the same on another channel, isn't the knob's.
	world.cc(21, 100);
	world.cc(20, 100, 1);
	LONGS_EQUAL(0, world.ofSynth(params::LOCAL_LPF_FREQ));
}

// The patch cable strength menu creates a route with the polarity it shows. Turned down to zero, the route is
// deleted; turned up again, it's created again with the polarity the menu shows, not its source's default.
TEST(InstrumentInputTests, APatchCableRecreatedFromItsMenuHasThePolarityItShows) {
	namespace menu_item = deluge::gui::menu_item;
	Instruments world;
	// The sound editor on the synth's clip, from the instrument clip view.
	setRootUILowLevel(&instrumentClipView);
	world.song->setCurrentClip(world.synth_clip);
	soundEditor.currentSound = world.synth;
	soundEditor.currentModControllable = world.synth;
	soundEditor.currentParamManager = &world.synth_clip->paramManager;
	soundEditor.patchingParamSelected = params::LOCAL_PITCH_ADJUST;
	menu_item::source_selection::regularMenu.s = PatchSource::LFO_GLOBAL_1;
	auto& menu = menu_item::patch_cable_strength::regularMenu;
	const Polarity shown =
	    FlashStorage::defaultPatchCablePolarity == Polarity::BIPOLAR ? Polarity::UNIPOLAR : Polarity::BIPOLAR;
	menu.beginSession(nullptr);
	menu.buttonAction(shown == Polarity::BIPOLAR ? deluge::hid::button::MIDI : deluge::hid::button::CV, true, false);
	PatchCableSet* cables = world.synth_clip->paramManager.getPatchCableSet();
	auto polarity = [&] {
		uint32_t c = cables->getPatchCableIndex(PatchSource::LFO_GLOBAL_1, menu.getDestinationDescriptor());
		CHECK(c != kNoSelection);
		return cables->patchCables[c].polarity;
	};
	for (int32_t value : {2500, 0, 2500}) {
		menu.setValue(value);
		menu.writeCurrentValue();
	}
	CHECK(polarity() == shown);
	menu.endSession();
	soundEditor.currentSound = nullptr;
	soundEditor.currentModControllable = nullptr;
	soundEditor.currentParamManager = nullptr;
	world.song->setCurrentClip(nullptr);
	showNoUI();
}

// A kit offers a CC to its own knobs, then to each of its clip's rows' sound drums
// (Kit::offerReceivedCCToLearnedParams()). One CC learned to both turns both.
TEST(InstrumentInputTests, AKitPassesALearnedCCToItsOwnKnobsAndItsDrums) {
	Instruments world;
	world.learn(*world.drum, 21, params::LOCAL_PAN);
	world.learn(*world.kit, 22, kPan);
	world.cc(21, 100);
	const int32_t drum_turned = world.ofDrum(params::LOCAL_PAN);
	CHECK(drum_turned != 0);
	LONGS_EQUAL(0, world.ofKit(params::UNPATCHED_PAN));
	world.cc(22, 90);
	const int32_t kit_turned = world.ofKit(params::UNPATCHED_PAN);
	CHECK(kit_turned != 0);
	LONGS_EQUAL(drum_turned, world.ofDrum(params::LOCAL_PAN));

	world.learn(*world.drum, 23, params::LOCAL_PAN);
	world.learn(*world.kit, 23, kPan);
	world.cc(23, 64);
	LONGS_EQUAL(0, world.ofDrum(params::LOCAL_PAN));
	LONGS_EQUAL(0, world.ofKit(params::UNPATCHED_PAN));
}

// An audio output passes a learned CC to its own knobs (AudioOutput::offerReceivedCCToLearnedParams()).
TEST(InstrumentInputTests, AnAudioOutputPassesALearnedCCToItsKnobs) {
	Instruments world;
	world.learn(*world.audio, 24, kPan);
	world.cc(24, 80);
	CHECK(world.ofAudio(params::UNPATCHED_PAN) != 0);
	world.cc(24, 64);
	LONGS_EQUAL(0, world.ofAudio(params::UNPATCHED_PAN));
}

// A learned knob turned while a region of its clip is step-edited sets the region as a step, also while the
// automation editor is shown with its interpolation on: a region write ramps only where its caller asks, as the
// editor does for what it writes (RegionInterpolation), not by which screen is shown.
TEST(InstrumentInputTests, ALearnedKnobsRegionWriteStepsWhileTheAutomationEditorIsShown) {
	Instruments world;
	world.learn(*world.synth, 33, params::LOCAL_PAN);
	std::array<char, MODEL_STACK_MAX_SIZE> memory{};
	ModelStackWithAutoParam* lane = world.stack(memory)
	                                    ->addTimelineCounter(world.synth_clip)
	                                    ->addOtherTwoThingsButNoNoteRow(world.synth, &world.synth_clip->paramManager)
	                                    ->getPatchedAutoParamFromId(params::LOCAL_PAN);
	AutoParam* pan = lane->autoParam;
	// A curve with a node either side of the region.
	CHECK(pan->setNodeAtPos(0, 0, false) >= 0);
	CHECK(pan->setNodeAtPos(72, 0, false) >= 0);

	setRootUILowLevel(&automationView);
	CHECK(automationView.interpolation);
	view.activeModControllableModelStack.setTimelineCounter(world.synth_clip);
	view.modPos = 24;
	view.modLength = 24;
	world.cc(33, 127);
	int32_t in = pan->getValuePossiblyAtPos(12, lane);
	int32_t out = pan->getValuePossiblyAtPos(30, lane);
	int32_t region = pan->getValuePossiblyAtPos(24, lane);
	view.modLength = 0;
	view.modPos = 0xFFFFFFFF;
	view.activeModControllableModelStack.setTimelineCounter(nullptr);
	showNoUI();

	CHECK(region > 0);
	CHECK_EQUAL(0, in);
	CHECK_EQUAL(region, out);
}

// Pitch bend learned to a parameter reaches a synth, a kit and an audio output through each one's forwarding
// (offerReceivedPitchBendToLearnedParams()).
TEST(InstrumentInputTests, EveryInstrumentPassesLearnedPitchBendOn) {
	Instruments world;
	world.learn(*world.synth, kBend, params::LOCAL_PAN);
	world.learn(*world.kit, kBend, kPan);
	world.learn(*world.audio, kBend, kPan);
	auto pans = [&] {
		return std::array<int32_t, 3>{world.ofSynth(params::LOCAL_PAN), world.ofKit(params::UNPATCHED_PAN),
		                              world.ofAudio(params::UNPATCHED_PAN)};
	};
	world.bend(0, 96);
	for (int32_t pan : pans()) {
		LONGS_EQUAL(Instruments::bent(0, 96), pan);
	}
	world.bend(0, 32);
	for (int32_t pan : pans()) {
		LONGS_EQUAL(Instruments::bent(0, 32), pan);
	}
}

// Pitch bend learned to a kit drum's parameter sets it in the drum's row, as a CC learned to it does. The kit names
// the row to its drum; without it the drum's parameter was looked up among the kit's own, which has none of them
// (firmware error E411).
TEST(InstrumentInputTests, AKitPassesLearnedPitchBendToADrumsRow) {
	Instruments world;
	world.learn(*world.drum, kBend, params::LOCAL_PAN);
	world.bend(0, 96);
	LONGS_EQUAL(Instruments::bent(0, 96), world.ofDrum(params::LOCAL_PAN));
	LONGS_EQUAL(0, world.ofKit(params::UNPATCHED_PAN));
	world.bend(0, 32);
	LONGS_EQUAL(Instruments::bent(0, 32), world.ofDrum(params::LOCAL_PAN));
}

// MIDI Follow sends a CC to the parameter mapped to it in the clip the UI is in, through that clip's instrument
// (Output::getModelStackWithParam()): a synth's sound, a kit's selected drum or, with affect-entire, the kit itself,
// and an audio output.
TEST(InstrumentInputTests, MidiFollowTurnsTheCurrentClipsParameter) {
	Instruments world;
	world.follow(kFollowA, 5);
	constexpr uint8_t pan_cc = 10; // MIDI Follow's default CC for pan

	world.song->setCurrentClip(world.synth_clip);
	world.cc(pan_cc, 100, 5);
	const int32_t turned = world.ofSynth(params::LOCAL_PAN);
	CHECK(turned != 0);
	LONGS_EQUAL(0, world.ofDrum(params::LOCAL_PAN));
	LONGS_EQUAL(0, world.ofKit(params::UNPATCHED_PAN));
	LONGS_EQUAL(0, world.ofAudio(params::UNPATCHED_PAN));
	// Not on another channel.
	world.cc(pan_cc, 20, 6);
	LONGS_EQUAL(turned, world.ofSynth(params::LOCAL_PAN));

	world.song->setCurrentClip(world.kit_clip);
	world.kit->selectedDrum = world.drum;
	world.kit_clip->affectEntire = false;
	world.cc(pan_cc, 100, 5);
	CHECK(world.ofDrum(params::LOCAL_PAN) != 0);
	LONGS_EQUAL(0, world.ofKit(params::UNPATCHED_PAN));
	world.kit_clip->affectEntire = true;
	world.cc(pan_cc, 90, 5);
	CHECK(world.ofKit(params::UNPATCHED_PAN) != 0);

	world.song->setCurrentClip(world.audio_clip);
	world.cc(pan_cc, 80, 5);
	CHECK(world.ofAudio(params::UNPATCHED_PAN) != 0);
	LONGS_EQUAL(turned, world.ofSynth(params::LOCAL_PAN));
}

// Arrangement recording records a session clip's automation into the take it makes of it in the arrangement
// (Clip::possiblyCloneForArrangementRecording()). A CC MIDI Follow sends to the clip goes to the take too: the
// session clip keeps the automation it had.
TEST(InstrumentInputTests, MidiFollowRecordsArrangementAutomationIntoTheTake) {
	Instruments world;
	world.follow(kFollowA, 5);
	FollowMapping pan(20, params::LOCAL_PAN);
	world.song->setCurrentClip(world.synth_clip);
	std::array<char, MODEL_STACK_MAX_SIZE> memory{};
	// The take arrangement recording has made of the synth's clip, and is recording into.
	auto* take = create<InstrumentClip>(world.song);
	take->loopLength = 96;
	CHECK(take->setInstrument(world.synth, world.song, nullptr) == Error::NONE);
	CHECK(world.song->arrangementOnlyClips.insertClipAtIndex(take, 0) == Error::NONE);
	take->section = 255;
	take->beingRecordedFromClip = world.synth_clip;
	world.synth->setActiveClip(world.stack(memory)->addTimelineCounter(take), PgmChangeSend::NEVER);
	for (Clip* clip : {static_cast<Clip*>(world.synth_clip), static_cast<Clip*>(take)}) {
		// Playback sets each clip's position as it starts (Clip::setPos()); a clip's constructor leaves it unset.
		clip->lastProcessedPos = 0;
		clip->activeIfNoSolo = true;
		clip->armedForRecording = true;
	}
	currentPlaybackMode = &session;
	playbackHandler.playbackState = PLAYBACK_CLOCK_INTERNAL_ACTIVE;
	playbackHandler.recording = RecordingMode::ARRANGEMENT;
	playbackHandler.ticksLeftInCountIn = 0;

	world.cc(20, 100, 5);
	const bool session_automated =
	    world.synth_clip->paramManager.getPatchedParamSet()->params[params::LOCAL_PAN].isAutomated();
	const bool take_automated = take->paramManager.getPatchedParamSet()->params[params::LOCAL_PAN].isAutomated();
	playbackHandler.playbackState = 0;
	playbackHandler.recording = RecordingMode::OFF;
	currentPlaybackMode = nullptr;
	world.song->setCurrentClip(nullptr);
	take->beingRecordedFromClip = nullptr;

	CHECK_FALSE(session_automated);
	CHECK(take_automated);
}

// MIDI Follow's Track channels each send to one output's active clip. Which output a channel has is the firmware's
// to say (MidiFollow::getTracks()); here each of three channels turns one instrument, and no two the same one.
TEST(InstrumentInputTests, EachMidiFollowTrackChannelTurnsOneOutput) {
	Instruments world;
	constexpr uint8_t pan_cc = 10;
	for (int32_t t = 0; t < 3; ++t) {
		world.follow(kNumMIDIFollowChannelTypes + t, static_cast<uint8_t>(8 + t));
	}
	world.kit->selectedDrum = world.drum;
	world.kit_clip->affectEntire = true;
	std::array<bool, 4> turned_by_any{};
	for (int32_t t = 0; t < 3; ++t) {
		const auto before = world.pans();
		world.cc(pan_cc, 100, static_cast<uint8_t>(8 + t));
		const auto after = world.pans();
		int32_t turned = 0;
		for (size_t i = 0; i < before.size(); ++i) {
			if (after.at(i) != before.at(i)) {
				++turned;
				CHECK_FALSE(turned_by_any.at(i));
				turned_by_any.at(i) = true;
			}
		}
		LONGS_EQUAL(1, turned);
	}
	// With affect-entire the kit's channel turns the kit, not its drum.
	CHECK(turned_by_any[0]);
	CHECK_FALSE(turned_by_any[1]);
	CHECK(turned_by_any[2]);
	CHECK(turned_by_any[3]);
}

// The sound editor's Master menu and its Vibrato item, which menus.cpp defines without declaring.
namespace deluge::gui {
// NOLINTBEGIN(readability-identifier-naming,cppcoreguidelines-avoid-non-const-global-variables)
extern menu_item::HorizontalMenu soundMasterMenu;
extern menu_item::patch_cable_strength::Fixed vibratoMenu;
// NOLINTEND(readability-identifier-naming,cppcoreguidelines-avoid-non-const-global-variables)
} // namespace deluge::gui

// A horizontal menu notifies the value an item's edit sets. Turning Vibrato, a patch cable's strength, on a synth
// with every cable slot used and without that route is refused, showing too many patch cables, which the menu leaves
// showing rather than replacing it with a notification of the value the edit didn't change. With a free slot, the
// edit creates the route and the menu notifies its value.
TEST(InstrumentInputTests, AHorizontalMenuLeavesARefusedCableEditsErrorShowing) {
	using deluge::gui::soundMasterMenu;
	using deluge::gui::vibratoMenu;
	Instruments world;
	setRootUILowLevel(&instrumentClipView);
	world.song->setCurrentClip(world.synth_clip);
	soundEditor.currentSound = world.synth;
	soundEditor.currentModControllable = world.synth;
	soundEditor.currentParamManager = &world.synth_clip->paramManager;
	PatchCableSet* cables = world.synth_clip->paramManager.getPatchCableSet();
	for (int32_t p = params::LOCAL_OSC_A_VOLUME; cables->numPatchCables < kMaxNumPatchCables; ++p) {
		cables->patchCables[cables->numPatchCables++].setup(PatchSource::VELOCITY, p, 0x10000000);
	}
	const uint32_t horizontal = runtimeFeatureSettings.get(RuntimeFeatureSettingType::HorizontalMenus);
	runtimeFeatureSettings.set(RuntimeFeatureSettingType::HorizontalMenus, RuntimeFeatureStateToggle::On);
	soundMasterMenu.beginSession(&vibratoMenu);
	vibratoMenu.readCurrentValue();
	firmware_host::shownError() = Error::NONE;
	firmware_host::notificationsShown() = 0;
	soundMasterMenu.selectEncoderAction(1);
	CHECK(firmware_host::shownError() == Error::TOO_MANY_PATCH_CABLES);
	CHECK_EQUAL(0, firmware_host::notificationsShown());

	--cables->numPatchCables;
	firmware_host::shownError() = Error::NONE;
	soundMasterMenu.selectEncoderAction(1);
	CHECK(firmware_host::shownError() == Error::NONE);
	CHECK_EQUAL(1, firmware_host::notificationsShown());
	CHECK(cables->getPatchCableIndex(PatchSource::LFO_GLOBAL_1, vibratoMenu.getDestinationDescriptor())
	      != kNoSelection);

	runtimeFeatureSettings.set(RuntimeFeatureSettingType::HorizontalMenus, horizontal);
	soundEditor.currentSound = nullptr;
	soundEditor.currentModControllable = nullptr;
	soundEditor.currentParamManager = nullptr;
	world.song->setCurrentClip(nullptr);
	showNoUI();
}
