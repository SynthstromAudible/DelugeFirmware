// MIDI input reaching the firmware's own instruments. Everything from PlaybackHandler::midiCCReceived() and
// pitchBendReceived() to the parameter is the firmware's: the dispatch (playback/parameter_input.cpp), each
// instrument's way of passing the message on (SoundInstrument, Kit and its SoundDrums, AudioOutput), the
// learned-knob handlers, MIDI Follow, and what holds an edit while a song is written (Output::SongWrite).
#include "CppUTest/TestHarness.h"
#include "automation_editor.h"
#include "firmware_host.h"
#include "gui/menu_item/file_selector.h"
#include "gui/menu_item/horizontal_menu.h"
#include "gui/menu_item/patch_cable_strength/fixed.h"
#include "gui/menu_item/patch_cable_strength/regular.h"
#include "gui/menu_item/source_selection/regular.h"
#include "gui/menu_item/synth_mode.h"
#include "gui/ui/browser/sample_browser.h"
#include "gui/ui/sound_editor.h"
#include "gui/ui/ui.h"
#include "gui/views/arranger_view.h"
#include "gui/views/automation_view.h"
#include "gui/views/instrument_clip_view.h"
#include "gui/views/performance_view.h"
#include "gui/views/session_view.h"
#include "gui/views/view.h"
#include "hid/button.h"
#include "hid/buttons.h"
#include "instruments.h"
#include "loaded_song.h"
#include "model/mod_controllable/mod_controllable_audio.h"
#include "model/settings/runtime_feature_settings.h"
#include "modulation/midi/midi_param.h"
#include "modulation/midi/midi_param_collection.h"
#include "modulation/patch/patch_cable_set.h"
#include "processing/engines/audio_engine.h"
#include "storage/flash_storage.h"
#include "storage/storage_manager.h"
#include <array>
#include <limits>
#include <optional>
#include <string>
#include <vector>

namespace {
constexpr uint8_t kModWheel = 1;
// The CCs MIDI Follow's Track channels take as a track's mute and solo (io/midi/midi_follow.cpp).
constexpr uint8_t kTrackMute = 89;
constexpr uint8_t kTrackSolo = 90;

// The MIDI channel of the synth's Track channel, once each of the song's three outputs has one (channels 8 to 10).
// Which output a Track channel has is the firmware's to say, so this finds the one whose mod wheel reaches the synth.
uint8_t synthsTrackChannel(Instruments& world) {
	for (int32_t t = 0; t < 3; ++t) {
		world.follow(kNumMIDIFollowChannelTypes + t, static_cast<uint8_t>(8 + t));
	}
	for (uint8_t channel = 8; channel < 11; ++channel) {
		world.cc(kModWheel, 50, channel);
		if (world.modWheel() == Instruments::wheelAt(50)) {
			world.cc(kModWheel, 0, channel);
			return channel;
		}
	}
	FAIL("no Track channel reaches the synth");
	return 0;
}
} // namespace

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
	firmware_host::showNoUI();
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

namespace {
// The automation editor on the synth clip's pan, the clip two pads long: 24 ticks, twelve to a pad, so pads 0 and 1 are
// in it and the grid shows the rest past its end.
class PanEditor {
public:
	PanEditor(Instruments& world, bool pad_selection) : world_(world) {
		world.song->setCurrentClip(world.synth_clip);
		world.synth_clip->loopLength = 24;
		world.song->xZoom[NAVIGATION_CLIP] = 12;
		world.song->xScroll[NAVIGATION_CLIP] = 0;
		world.synth_clip->lastSelectedParamID = params::LOCAL_PAN;
		world.synth_clip->lastSelectedParamKind = params::Kind::PATCHED;
		automationView.onArrangerView = false;
		automationView.navSysId = NAVIGATION_CLIP;
		automationView.initPadSelection();
		automationView.padSelectionOn = pad_selection;
		deluge::gui::setRootUILowLevel(&automationView);
		// The clip's knobs are the ones the editor turns, as when it regains focus (AutomationView::focusRegained()).
		view.setActiveModControllableTimelineCounter(world.synth_clip);
	}
	~PanEditor() {
		view.setActiveModControllableTimelineCounter(nullptr);
		automationView.initPadSelection();
		automationView.padSelectionOn = false;
		world_.song->setCurrentClip(nullptr);
		firmware_host::showNoUI();
	}
	PanEditor(const PanEditor&) = delete;
	PanEditor& operator=(const PanEditor&) = delete;
	PanEditor(PanEditor&&) = delete;
	PanEditor& operator=(PanEditor&&) = delete;

	// Pan at a position in the clip, as its automation plays it.
	[[nodiscard]] int32_t panAt(int32_t pos) const {
		std::array<char, MODEL_STACK_MAX_SIZE> memory{};
		ModelStackWithAutoParam* lane =
		    world_.stack(memory)
		        ->addTimelineCounter(world_.synth_clip)
		        ->addOtherTwoThingsButNoNoteRow(world_.synth, &world_.synth_clip->paramManager)
		        ->getPatchedAutoParamFromId(params::LOCAL_PAN);
		return lane->autoParam->getValuePossiblyAtPos(pos, lane);
	}
	// The pads held.
	[[nodiscard]] static std::vector<int32_t> held() {
		std::vector<int32_t> pads;
		for (auto& press : instrumentClipView.editPadPresses) {
			if (press.isActive) {
				pads.push_back(press.xDisplay);
			}
		}
		return pads;
	}

private:
	Instruments& world_;
};
} // namespace

// A pad past the clip's end has no step, so it isn't part of a two-pad selection: pressed while a pad in the clip is
// held, it's ignored, and the held pad stays the one the encoder turns.
TEST(InstrumentInputTests, APadPastAClipsEndPressedWhileOneInItIsHeldIsIgnored) {
	Instruments world;
	PanEditor editor(world, false);
	automationView.padAction(1, 4, 127);
	automationView.padAction(2, 6, 127);
	// Held long enough for the encoder to turn its step, as on the device.
	AudioEngine::audioSampleTimer += kEditPadHoldTime + 1;
	const bool two_selected = automationView.multiPadPressSelected;
	const std::vector<int32_t> held = PanEditor::held();
	const int32_t before = editor.panAt(12);
	const std::string held_misrendered = misrendered({1}, {});
	automationView.modEncoderAction(0, 1);
	const int32_t after = editor.panAt(12);
	const std::string turned_misrendered = misrendered({1}, {});
	automationView.padAction(2, 6, 0);
	automationView.padAction(1, 4, 0);

	CHECK_FALSE(two_selected);
	CHECK(held == std::vector<int32_t>{1});
	CHECK(after != before);
	STRCMP_EQUAL("", held_misrendered.c_str());
	STRCMP_EQUAL("", turned_misrendered.c_str());
}

// The other way round: a pad in the clip pressed while one past its end is held is selected alone, and is the one the
// encoder turns.
TEST(InstrumentInputTests, APadInAClipPressedWhileOnePastItsEndIsHeldIsSelectedAlone) {
	Instruments world;
	PanEditor editor(world, false);
	automationView.padAction(2, 6, 127);
	automationView.padAction(1, 4, 127);
	// Held long enough for the encoder to turn its step, as on the device.
	AudioEngine::audioSampleTimer += kEditPadHoldTime + 1;
	const bool two_selected = automationView.multiPadPressSelected;
	const std::vector<int32_t> held = PanEditor::held();
	const int32_t before = editor.panAt(12);
	const std::string held_misrendered = misrendered({1}, {});
	automationView.modEncoderAction(0, 1);
	const int32_t after = editor.panAt(12);
	const std::string turned_misrendered = misrendered({1}, {});
	automationView.padAction(1, 4, 0);
	automationView.padAction(2, 6, 0);

	CHECK_FALSE(two_selected);
	CHECK(held == std::vector<int32_t>{1});
	CHECK(after != before);
	STRCMP_EQUAL("", held_misrendered.c_str());
	STRCMP_EQUAL("", turned_misrendered.c_str());
}

// The right encoder turns the last step of two pads selected. A selection made in the clip, which then shortens so its
// right pad lies past the end, has no step there to turn: the clip's last step, which the selection's end is clamped
// to, isn't the pad's, so the turn leaves the clip's automation as it was.
TEST(InstrumentInputTests, TheAutomationEditorsRightEncoderLeavesAClipAloneOnAPadPastItsEnd) {
	Instruments world;
	PanEditor editor(world, true);
	AutoParam& pan = world.synth_clip->paramManager.getPatchedParamSet()->params[params::LOCAL_PAN];
	const int32_t before = pan.getCurrentValue();
	automationView.padAction(0, 4, 127);
	automationView.padAction(1, 4, 127);
	const bool both_selected = automationView.multiPadPressSelected;
	world.synth_clip->loopLength = 12;
	automationView.modEncoderAction(1, 1);
	const std::string turned_misrendered = misrendered({0, 1}, {0, 1});
	automationView.padAction(1, 4, 0);
	automationView.padAction(0, 4, 0);

	CHECK(both_selected);
	CHECK_FALSE(pan.isAutomated());
	LONGS_EQUAL(before, pan.getCurrentValue());
	STRCMP_EQUAL("", turned_misrendered.c_str());
}

// A pad past the clip's end pressed in pad selection mode has no step to select, so it's ignored: a pad selected
// alone, or two selected, stay selected, for the gold knobs to turn.
TEST(InstrumentInputTests, APadPastAClipsEndPressedInPadSelectionModeIsIgnored) {
	Instruments world;
	PanEditor editor(world, true);
	// Eight pads of the grid's sixteen in the clip.
	world.synth_clip->loopLength = 96;
	automationView.padAction(3, 4, 127);
	automationView.padAction(3, 4, 0);
	automationView.padAction(10, 4, 127);
	automationView.padAction(10, 4, 0);
	const bool fourth_still_selected = !automationView.multiPadPressSelected && automationView.leftPadSelectedX == 3;
	const int32_t before = editor.panAt(36);
	const std::string fourth_misrendered = misrendered({3}, {3});
	automationView.modEncoderAction(0, 8);
	const bool fourth_turned = editor.panAt(36) != before;
	const std::string turned_misrendered = misrendered({3}, {3});
	// Two pads selected, then the pad past the end tapped.
	automationView.padAction(0, 4, 127);
	automationView.padAction(5, 4, 127);
	automationView.padAction(0, 4, 0);
	automationView.padAction(5, 4, 0);
	automationView.padAction(10, 4, 127);
	automationView.padAction(10, 4, 0);

	CHECK(fourth_still_selected);
	CHECK(fourth_turned);
	CHECK(automationView.multiPadPressSelected);
	LONGS_EQUAL(0, automationView.leftPadSelectedX);
	LONGS_EQUAL(5, automationView.rightPadSelectedX);
	STRCMP_EQUAL("", fourth_misrendered.c_str());
	STRCMP_EQUAL("", turned_misrendered.c_str());
	STRCMP_EQUAL("", misrendered({0, 5}, {0, 5}).c_str());
}

// A turn of the horizontal encoder, e.g. shortening the clip with shift held, ends a two-pad selection, and in pad
// selection mode leaves its left pad selected alone: the display and both knob indicators then show that pad's value,
// not the right pad's too.
TEST(InstrumentInputTests, ShorteningAClipShowsTheLeftOfTwoSelectedPadsAlone) {
	Instruments world;
	PanEditor editor(world, true);
	// All sixteen pads in the clip, so shortening it a pad keeps the zoom.
	world.synth_clip->loopLength = 192;
	// The last pad's pan turned up, so the first and last pads' values differ.
	automationView.padAction(15, 4, 127);
	automationView.padAction(15, 4, 0);
	for (int32_t turn = 0; turn < 8; ++turn) {
		automationView.modEncoderAction(0, 1);
	}
	// The first pad let go of first, so the last pad's value is the one last taken up.
	automationView.padAction(0, 4, 127);
	automationView.padAction(15, 4, 127);
	automationView.padAction(0, 4, 0);
	automationView.padAction(15, 4, 0);
	const bool two_selected = automationView.multiPadPressSelected;
	const uint8_t first_pads_level = indicator_leds::knobIndicatorLevels[0];
	const bool levels_differed = first_pads_level != indicator_leds::knobIndicatorLevels[1];
	const std::string two_misrendered = misrendered({0, 15}, {0, 15});
	Buttons::commandToggleShift(true);
	automationView.horizontalEncoderAction(-1);
	Buttons::commandToggleShift(false);

	CHECK(two_selected);
	CHECK(levels_differed);
	LONGS_EQUAL(180, world.synth_clip->loopLength);
	CHECK_FALSE(automationView.multiPadPressSelected);
	LONGS_EQUAL(0, automationView.leftPadSelectedX);
	LONGS_EQUAL(first_pads_level, indicator_leds::knobIndicatorLevels[0]);
	LONGS_EQUAL(first_pads_level, indicator_leds::knobIndicatorLevels[1]);
	STRCMP_EQUAL("", two_misrendered.c_str());
	STRCMP_EQUAL("", misrendered({0}, {0}).c_str());
}

// With pads held, a turn of the horizontal encoder neither scrolls, zooms nor changes the clip's length, so two held
// stay selected through it, for the display and the gold knobs to keep showing and turning both.
TEST(InstrumentInputTests, AHorizontalTurnWhileTwoPadsAreHeldKeepsThemSelected) {
	Instruments world;
	PanEditor editor(world, false);
	world.synth_clip->loopLength = 192;
	automationView.padAction(0, 4, 127);
	automationView.padAction(15, 4, 127);
	const bool two_selected = automationView.multiPadPressSelected;
	automationView.horizontalEncoderAction(1);
	const bool still_selected = automationView.multiPadPressSelected && automationView.rightPadSelectedX == 15;
	const std::string turned_misrendered = misrendered({0, 15}, {});
	automationView.padAction(15, 4, 0);
	automationView.padAction(0, 4, 0);

	CHECK(two_selected);
	CHECK(still_selected);
	STRCMP_EQUAL("", turned_misrendered.c_str());
}

// A turn of the horizontal encoder which scrolls nothing, e.g. with all of a short clip on the grid, leaves two pads
// selected in pad selection mode as they were: their steps haven't moved.
TEST(InstrumentInputTests, ATurnThatScrollsNothingKeepsTwoSelectedPads) {
	Instruments world;
	PanEditor editor(world, true);
	// Eight pads of the grid's sixteen in the clip, so there's nowhere to scroll.
	world.synth_clip->loopLength = 96;
	automationView.padAction(0, 4, 127);
	automationView.padAction(5, 4, 127);
	automationView.padAction(0, 4, 0);
	automationView.padAction(5, 4, 0);
	const bool two_selected = automationView.multiPadPressSelected;
	automationView.horizontalEncoderAction(1);

	CHECK(two_selected);
	LONGS_EQUAL(0, world.song->xScroll[NAVIGATION_CLIP]);
	CHECK(automationView.multiPadPressSelected);
	LONGS_EQUAL(0, automationView.leftPadSelectedX);
	LONGS_EQUAL(5, automationView.rightPadSelectedX);
	STRCMP_EQUAL("", misrendered({0, 5}, {0, 5}).c_str());
}

// Shifting the automation, the vertical encoder held and the horizontal turned, leaves the grid's steps where they are,
// so two pads selected in pad selection mode stay selected through it, as through a turn that scrolls nothing. The
// display and the gold knobs' indicators then show the values shifted under them.
TEST(InstrumentInputTests, ShiftingTheAutomationKeepsTwoSelectedPadsShowingTheirNewValues) {
	Instruments world;
	PanEditor editor(world, true);
	world.synth_clip->loopLength = 192;
	// The last pad's pan turned up, so a shift a step right moves it under the first pad.
	automationView.padAction(15, 4, 127);
	automationView.padAction(15, 4, 0);
	for (int32_t turn = 0; turn < 8; ++turn) {
		automationView.modEncoderAction(0, 1);
	}
	automationView.padAction(0, 4, 127);
	automationView.padAction(15, 4, 127);
	automationView.padAction(0, 4, 0);
	automationView.padAction(15, 4, 0);
	const bool two_selected = automationView.multiPadPressSelected;
	const std::array<uint8_t, 2> before{indicator_leds::knobIndicatorLevels[0], indicator_leds::knobIndicatorLevels[1]};
	const std::string two_misrendered = misrendered({0, 15}, {0, 15});
	Buttons::buttonAction(deluge::hid::button::Y_ENC, true, false);
	automationView.horizontalEncoderAction(1);
	Buttons::buttonAction(deluge::hid::button::Y_ENC, false, false);

	CHECK(two_selected);
	CHECK(before[0] != before[1]);
	STRCMP_EQUAL("", two_misrendered.c_str());
	CHECK(automationView.multiPadPressSelected);
	LONGS_EQUAL(0, automationView.leftPadSelectedX);
	LONGS_EQUAL(15, automationView.rightPadSelectedX);
	// The first pad now has the last's value, and the last its neighbour's, as the first had.
	LONGS_EQUAL(before[1], indicator_leds::knobIndicatorLevels[0]);
	LONGS_EQUAL(before[0], indicator_leds::knobIndicatorLevels[1]);
	STRCMP_EQUAL("", misrendered({0, 15}, {0, 15}).c_str());
}

// And a pad selected alone shows the value shifted under it.
TEST(InstrumentInputTests, ShiftingTheAutomationShowsTheValueShiftedUnderASelectedPad) {
	Instruments world;
	PanEditor editor(world, true);
	world.synth_clip->loopLength = 192;
	automationView.padAction(15, 4, 127);
	automationView.padAction(15, 4, 0);
	for (int32_t turn = 0; turn < 8; ++turn) {
		automationView.modEncoderAction(0, 1);
	}
	const uint8_t last_pads_level = indicator_leds::knobIndicatorLevels[0];
	automationView.padAction(0, 4, 127);
	automationView.padAction(0, 4, 0);
	const uint8_t first_pads_level = indicator_leds::knobIndicatorLevels[0];
	Buttons::buttonAction(deluge::hid::button::Y_ENC, true, false);
	automationView.horizontalEncoderAction(1);
	Buttons::buttonAction(deluge::hid::button::Y_ENC, false, false);

	CHECK(last_pads_level != first_pads_level);
	CHECK_FALSE(automationView.multiPadPressSelected);
	LONGS_EQUAL(0, automationView.leftPadSelectedX);
	LONGS_EQUAL(last_pads_level, indicator_leds::knobIndicatorLevels[0]);
	LONGS_EQUAL(last_pads_level, indicator_leds::knobIndicatorLevels[1]);
	STRCMP_EQUAL("", misrendered({0}, {0}).c_str());
}

// A pad selected in pad selection mode stays on its column through a scroll to another page, where the column is
// another step: the display and both knob indicators then show that step's value.
TEST(InstrumentInputTests, ScrollingShowsTheStepUnderTheSelectedPad) {
	Instruments world;
	PanEditor editor(world, true);
	// Two pages, the second panned hard right.
	world.synth_clip->loopLength = 384;
	std::array<char, MODEL_STACK_MAX_SIZE> memory{};
	ModelStackWithAutoParam* lane = world.stack(memory)
	                                    ->addTimelineCounter(world.synth_clip)
	                                    ->addOtherTwoThingsButNoNoteRow(world.synth, &world.synth_clip->paramManager)
	                                    ->getPatchedAutoParamFromId(params::LOCAL_PAN);
	CHECK(lane->autoParam->setNodeAtPos(0, 0, false) >= 0);
	CHECK(lane->autoParam->setNodeAtPos(192, std::numeric_limits<int32_t>::max(), false) >= 0);
	automationView.padAction(0, 4, 127);
	automationView.padAction(0, 4, 0);
	const uint8_t first_pages_level = indicator_leds::knobIndicatorLevels[0];
	const std::string first_page_misrendered = misrendered({0}, {0});
	automationView.horizontalEncoderAction(1);
	// The scroll's animation, which the tests don't run, would end its UI mode.
	currentUIMode &= ~UI_MODE_HORIZONTAL_SCROLL;

	LONGS_EQUAL(192, world.song->xScroll[NAVIGATION_CLIP]);
	LONGS_EQUAL(64, first_pages_level);
	LONGS_EQUAL(128, indicator_leds::knobIndicatorLevels[0]);
	LONGS_EQUAL(128, indicator_leds::knobIndicatorLevels[1]);
	STRCMP_EQUAL("", first_page_misrendered.c_str());
	STRCMP_EQUAL("", misrendered({0}, {0}).c_str());
}

// A pad of two selected, tapped, is then selected alone, and shows its value as a pad selected alone does, at its
// step's middle: not at its edge, where two selected show it from.
TEST(InstrumentInputTests, APadOfTwoSelectedTappedShowsItsValueAsOneSelectedAlone) {
	Instruments world;
	PanEditor editor(world, true);
	world.synth_clip->loopLength = 192;
	automationView.padAction(0, 4, 127);
	automationView.padAction(15, 4, 127);
	automationView.padAction(0, 4, 0);
	automationView.padAction(15, 4, 0);
	// A ramp from the first pad's start, panned hard left, to the last pad's end, panned hard right.
	for (int32_t turn = 0; turn < 80; ++turn) {
		automationView.modEncoderAction(0, -1);
		automationView.modEncoderAction(1, 1);
	}
	const bool two_selected = automationView.multiPadPressSelected;
	const std::string two_misrendered = misrendered({0, 15}, {0, 15});
	automationView.padAction(0, 4, 127);
	automationView.padAction(0, 4, 0);
	const bool one_selected = !automationView.multiPadPressSelected && automationView.rightPadSelectedX == kNoSelection;
	const std::array<uint8_t, 2> tapped{indicator_leds::knobIndicatorLevels[0], indicator_leds::knobIndicatorLevels[1]};
	const std::string tapped_misrendered = misrendered({0}, {0});
	// Tapped again, it's a pad selected alone throughout.
	automationView.padAction(0, 4, 127);
	automationView.padAction(0, 4, 0);

	CHECK(two_selected);
	CHECK(one_selected);
	LONGS_EQUAL(indicator_leds::knobIndicatorLevels[0], tapped[0]);
	LONGS_EQUAL(indicator_leds::knobIndicatorLevels[1], tapped[1]);
	STRCMP_EQUAL("", two_misrendered.c_str());
	STRCMP_EQUAL("", tapped_misrendered.c_str());
	STRCMP_EQUAL("", misrendered({0}, {0}).c_str());
}

// Turning one end of two pads selected in pad selection mode ramps the steps between them again, from the other end's
// value, which stays as it was however far the turned end goes.
TEST(InstrumentInputTests, TurningOneEndOfTwoSelectedPadsLeavesTheOther) {
	Instruments world;
	PanEditor editor(world, true);
	world.synth_clip->loopLength = 144;
	// The two ends' nodes: the first pad's first, and the sixth pad's last, a node (three ticks,
	// kParamNodeWidth in mod_controllable.cpp) before the pad's end at 72.
	constexpr int32_t left_end = 0;
	constexpr int32_t right_end = 69;
	automationView.padAction(0, 4, 127);
	automationView.padAction(5, 4, 127);
	automationView.padAction(0, 4, 0);
	automationView.padAction(5, 4, 0);
	const bool two_selected = automationView.multiPadPressSelected;
	const int32_t left_value = editor.panAt(left_end);
	const uint8_t left_level = indicator_leds::knobIndicatorLevels[0];
	const std::string selected_misrendered = misrendered({0, 5}, {0, 5});
	// The right end turned all the way up, then the left end all the way down.
	for (int32_t turn = 0; turn < 80; ++turn) {
		automationView.modEncoderAction(1, 1);
	}
	const std::array<int32_t, 2> values_after_right{editor.panAt(left_end), editor.panAt(right_end)};
	const std::array<uint8_t, 2> levels_after_right{indicator_leds::knobIndicatorLevels[0],
	                                                indicator_leds::knobIndicatorLevels[1]};
	const std::string right_misrendered = misrendered({0, 5}, {0, 5});
	for (int32_t turn = 0; turn < 80; ++turn) {
		automationView.modEncoderAction(0, -1);
	}

	CHECK(two_selected);
	// The right end's turn left the left end's value, and its indicator, as they were.
	LONGS_EQUAL(left_value, values_after_right[0]);
	LONGS_EQUAL(left_level, levels_after_right[0]);
	LONGS_EQUAL(std::numeric_limits<int32_t>::max(), values_after_right[1]);
	LONGS_EQUAL(128, levels_after_right[1]);
	// The left end's turn left the right end's value, and its indicator, as they were.
	LONGS_EQUAL(std::numeric_limits<int32_t>::min(), editor.panAt(left_end));
	LONGS_EQUAL(0, indicator_leds::knobIndicatorLevels[0]);
	LONGS_EQUAL(values_after_right[1], editor.panAt(right_end));
	LONGS_EQUAL(levels_after_right[1], indicator_leds::knobIndicatorLevels[1]);
	STRCMP_EQUAL("", selected_misrendered.c_str());
	STRCMP_EQUAL("", right_misrendered.c_str());
	STRCMP_EQUAL("", misrendered({0, 5}, {0, 5}).c_str());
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
	firmware_host::showNoUI();

	CHECK(region > 0);
	CHECK_EQUAL(0, in);
	CHECK_EQUAL(region, out);
}

// One relative CC is learned to a synth, a drum, its kit and an audio output. While the song is written each edit
// waits, and once it's written each is made once: the pans move one more step, not two.
TEST(InstrumentInputTests, EveryInstrumentsLearnedEditWaitsForASongWriteAndIsMadeOnce) {
	Instruments world;
	world.learnPans(30, true);
	world.cc(30, 1);
	const auto step = world.pans();
	for (int32_t pan : step) {
		CHECK(pan > 0);
	}
	{
		Output::SongWrite writing(world.song);
		world.cc(30, 1);
		const auto during = world.pans();
		for (size_t i = 0; i < step.size(); ++i) {
			LONGS_EQUAL(step.at(i), during.at(i));
		}
	}
	const auto after = world.pans();
	for (size_t i = 0; i < step.size(); ++i) {
		LONGS_EQUAL(2 * step.at(i), after.at(i));
	}
}

// Pitch bend learned to a parameter reaches a synth, a kit and an audio output through each one's forwarding
// (offerReceivedPitchBendToLearnedParams()), waits for a song's write, and is then made.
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
	{
		Output::SongWrite writing(world.song);
		world.bend(0, 32);
		for (int32_t pan : pans()) {
			LONGS_EQUAL(Instruments::bent(0, 96), pan);
		}
	}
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
	{
		Output::SongWrite writing(world.song);
		world.bend(0, 32);
		LONGS_EQUAL(Instruments::bent(0, 96), world.ofDrum(params::LOCAL_PAN));
	}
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

// A MIDI Follow edit waits for a song's write. A fader moved away and back during the write ends where it began:
// each message is taken from where the last one left the parameter, not from the value the write began with.
TEST(InstrumentInputTests, AMidiFollowFaderMovedAndReturnedDuringASongWriteEndsWhereItBegan) {
	Instruments world;
	world.follow(kFollowA, 5);
	constexpr uint8_t pan_cc = 10;
	world.song->setCurrentClip(world.synth_clip);
	world.cc(pan_cc, 64, 5);
	LONGS_EQUAL(0, world.ofSynth(params::LOCAL_PAN));
	{
		Output::SongWrite writing(world.song);
		world.cc(pan_cc, 72, 5);
		world.cc(pan_cc, 64, 5);
		LONGS_EQUAL(0, world.ofSynth(params::LOCAL_PAN));
	}
	LONGS_EQUAL(0, world.ofSynth(params::LOCAL_PAN));
	{
		Output::SongWrite writing(world.song);
		world.cc(pan_cc, 72, 5);
		LONGS_EQUAL(0, world.ofSynth(params::LOCAL_PAN));
	}
	CHECK(world.ofSynth(params::LOCAL_PAN) > 0);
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
// showing rather than replacing it with a notification of the value the edit didn't change. With Track Link on, the
// linked edit is refused the same way. With a free slot, the edit creates the route and the menu notifies its value.
TEST(InstrumentInputTests, AHorizontalMenuLeavesARefusedCableEditsErrorShowing) {
	using deluge::gui::soundMasterMenu;
	using deluge::gui::vibratoMenu;
	for (bool linked : {false, true}) {
		Instruments world;
		firmware_host::setTrackLink(*world.synth, linked);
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
		firmware_host::showNoUI();
	}
}

// A gold knob assigned to a route the synth lacks. Naming the knob's parameter, as holding it does, and drawing its
// indicator create nothing, so they take none of the clip's cable slots; turning the knob creates the route
// (View::getModelStackWithParam()).
TEST(InstrumentInputTests, AGoldKnobCreatesARouteTheSoundLacksOnlyWhenTurned) {
	Instruments world;
	ParamDescriptor route;
	route.setToHaveParamAndSource(params::LOCAL_PAN, PatchSource::LFO_GLOBAL_1);
	world.synth->modKnobs[*world.synth->getModKnobMode()][0].paramDescriptor = route;
	PatchCableSet* cables = world.synth_clip->paramManager.getPatchCableSet();
	const int32_t before = cables->numPatchCables;
	view.setActiveModControllableTimelineCounter(world.synth_clip);

	std::array<char, 30> name{};
	view.getParameterNameFromModEncoder(0, name.data());
	CHECK(name.front() != '\0');
	view.setKnobIndicatorLevel(0);
	LONGS_EQUAL(before, cables->numPatchCables);

	view.modEncoderAction(0, 1);
	LONGS_EQUAL(before + 1, cables->numPatchCables);
	ParamDescriptor pan;
	pan.setToHaveParamOnly(params::LOCAL_PAN);
	CHECK(cables->getPatchCableIndex(PatchSource::LFO_GLOBAL_1, pan) != kNoSelection);
}

// The automation editor looks a route up to draw it, select it or show its value, and creates it only for an edit
// which writes it (AutomationView::getModelStackWithParamForClip()). A route the clip lacks shows the value a turn
// edits: none.
TEST(InstrumentInputTests, TheAutomationEditorCreatesARouteOnlyForAnEdit) {
	Instruments world;
	ParamDescriptor route;
	route.setToHaveParamAndSource(params::LOCAL_PAN, PatchSource::LFO_GLOBAL_1);
	const auto id = static_cast<int32_t>(route.data);
	PatchCableSet* cables = world.synth_clip->paramManager.getPatchCableSet();
	const int32_t before = cables->numPatchCables;
	// The editor shows the current clip.
	world.song->setCurrentClip(world.synth_clip);
	std::array<char, MODEL_STACK_MAX_SIZE> memory{};
	auto* stack = world.stack(memory)->addTimelineCounter(world.synth_clip);

	ModelStackWithAutoParam* looked =
	    automationView.getModelStackWithParamForClip(stack, world.synth_clip, id, params::Kind::PATCH_CABLE);
	CHECK(looked->autoParam == nullptr);
	CHECK(looked->paramCollection == cables);
	LONGS_EQUAL(0, looked->paramCollection->getValueToShow(looked, -1));
	LONGS_EQUAL(before, cables->numPatchCables);

	ModelStackWithAutoParam* edited =
	    automationView.getModelStackWithParamForClip(stack, world.synth_clip, id, params::Kind::PATCH_CABLE, true);
	CHECK(edited->autoParam != nullptr);
	LONGS_EQUAL(before + 1, cables->numPatchCables);
}

// Performance view's Select encoder turns the value of the effect whose pad is held. It sets the value playing, as
// live input does, and turns on from that value (PerformanceView::getParameterValue()): with playback stopped, the
// song's automated pan moves a step for each detent, its automation left as it was.
TEST(InstrumentInputTests, PerformanceViewsSelectEncoderStepsAnAutomatedEffectOnEachDetent) {
	Instruments world;
	ParamManager& manager = world.song->paramManager;
	CHECK(manager.setupUnpatched() == Error::NONE);
	GlobalEffectable::initParams(&manager);
	CHECK(world.song->globalEffectable.bindPresetValues(&manager));
	std::array<char, MODEL_STACK_MAX_SIZE> memory{};
	ModelStackWithAutoParam* lane = world.song->getModelStackWithParam(
	    world.song->setupModelStackWithSongAsTimelineCounter(memory.data()), params::UNPATCHED_PAN);
	CHECK(lane->autoParam->setNodeAtPos(0, 0, false) >= 0);
	manager.getUnpatchedParamSet()->paramHasAutomationNow(manager.getUnpatchedParamSetSummary(), params::UNPATCHED_PAN);
	view.activeModControllableModelStack.setTimelineCounter(world.song);
	view.modPos = 0xFFFFFFFF;
	view.modLength = 0;
	performanceView.defaultEditingMode = true;
	performanceView.editingParam = false;
	performanceView.lastPadPress = {.isActive = true,
	                                .xDisplay = 1,
	                                .yDisplay = 2,
	                                .paramKind = params::Kind::UNPATCHED_GLOBAL,
	                                .paramID = params::UNPATCHED_PAN};
	auto knobPos = [&] { return lane->paramCollection->paramValueToKnobPos(lane->autoParam->getCurrentValue(), lane); };

	performanceView.selectEncoderAction(1);
	const int32_t first = knobPos();
	performanceView.selectEncoderAction(1);
	const int32_t second = knobPos();
	performanceView.defaultEditingMode = false;
	performanceView.lastPadPress = {};
	view.activeModControllableModelStack.setTimelineCounter(nullptr);

	LONGS_EQUAL(1, first);
	LONGS_EQUAL(2, second);
	CHECK(lane->autoParam->isAutomated());
}

// The automation editor's encoder turns the step of a pad held or selected. A pad past the clip's end has no step, so a
// press there creates no route, nor does the turn of the right one of two selected once the clip no longer reaches it;
// on a pad selected in the clip the turn creates the route it writes
// (AutomationEditorLayoutModControllable::createParamForWrite()), which selecting the pad didn't.
TEST(InstrumentInputTests, TheAutomationEditorsEncoderCreatesARouteOnlyWhereItWrites) {
	Instruments world;
	world.song->setCurrentClip(world.synth_clip);
	// The clip's knobs are the ones the editor turns, as when it regains focus (AutomationView::focusRegained()).
	view.setActiveModControllableTimelineCounter(world.synth_clip);
	// Two pads of the grid's sixteen span the clip.
	world.synth_clip->loopLength = 24;
	world.song->xZoom[NAVIGATION_CLIP] = 12;
	world.song->xScroll[NAVIGATION_CLIP] = 0;
	ParamDescriptor route;
	route.setToHaveParamAndSource(params::LOCAL_PAN, PatchSource::LFO_GLOBAL_1);
	world.synth_clip->lastSelectedParamID = static_cast<int32_t>(route.data);
	world.synth_clip->lastSelectedParamKind = params::Kind::PATCH_CABLE;
	automationView.onArrangerView = false;
	automationView.navSysId = NAVIGATION_CLIP;
	automationView.padSelectionOn = false;
	deluge::gui::setRootUILowLevel(&automationView);
	PatchCableSet* cables = world.synth_clip->paramManager.getPatchCableSet();
	const int32_t before = cables->numPatchCables;

	// A pad past the clip's end, pressed.
	automationView.padAction(5, 4, 127);
	automationView.padAction(5, 4, 0);
	const int32_t past_the_end = cables->numPatchCables;

	// Two pads selected in the clip, the right one turned once the clip no longer reaches it.
	automationView.padSelectionOn = true;
	automationView.padAction(0, 4, 127);
	automationView.padAction(1, 4, 127);
	automationView.padAction(1, 4, 0);
	automationView.padAction(0, 4, 0);
	world.synth_clip->loopLength = 12;
	automationView.modEncoderAction(1, 1);
	world.synth_clip->loopLength = 24;
	automationView.initPadSelection();
	const int32_t right_past_the_end = cables->numPatchCables;

	// A pad in the clip, selected.
	automationView.padSelectionOn = true;
	automationView.padAction(1, 4, 127);
	automationView.padAction(1, 4, 0);
	const int32_t selected = cables->numPatchCables;
	const std::string selected_misrendered = misrendered({1}, {1});
	automationView.modEncoderAction(0, 1);
	const int32_t turned = cables->numPatchCables;
	const std::string turned_misrendered = misrendered({1}, {1});
	automationView.padSelectionOn = false;
	view.setActiveModControllableTimelineCounter(nullptr);
	world.song->setCurrentClip(nullptr);
	firmware_host::showNoUI();

	LONGS_EQUAL(before, past_the_end);
	LONGS_EQUAL(before, right_past_the_end);
	LONGS_EQUAL(before, selected);
	LONGS_EQUAL(before + 1, turned);
	STRCMP_EQUAL("", selected_misrendered.c_str());
	STRCMP_EQUAL("", turned_misrendered.c_str());
}

// MIDI takeover's pickup leaves a parameter where it is until the controller reaches its value. A learned knob for a
// route the synth lacks is at none, the knob's bottom: a CC short of that creates no route, which would take one of
// the clip's slots for nothing, and nor does the CC reaching it, which changes nothing. The CC after, which moves it,
// creates it (ParamCollection::setValueFromControl()).
TEST(InstrumentInputTests, ALearnedKnobCreatesARouteOnlyOnceItPicksItsValueUp) {
	Instruments world;
	ParamDescriptor route;
	route.setToHaveParamAndSource(params::LOCAL_PAN, PatchSource::LFO_GLOBAL_1);
	CHECK(world.synth->learnKnob(&world.cable, route, 41, 0, 0, world.song));
	world.synth->midi_knobs.back().relative = false;
	PatchCableSet* cables = world.synth_clip->paramManager.getPatchCableSet();
	const int32_t before = cables->numPatchCables;
	const MIDITakeoverMode takeover = midiEngine.midiTakeover;
	midiEngine.midiTakeover = MIDITakeoverMode::PICKUP;

	world.cc(41, 25);
	const int32_t short_of_it = cables->numPatchCables;
	world.cc(41, 0);
	const int32_t reaching_it = cables->numPatchCables;
	world.cc(41, 10);
	const int32_t moved = cables->numPatchCables;
	midiEngine.midiTakeover = takeover;

	LONGS_EQUAL(before, short_of_it);
	LONGS_EQUAL(before, reaching_it);
	LONGS_EQUAL(before + 1, moved);
}

// Selecting a pad with playback stopped auditions the clip at that step: every parameter of the clip takes its value
// there (AutomationEditorLayoutModControllable::updateAutomationModPosition()). The route selected being one the clip
// lacks, which selecting doesn't create, doesn't stop the clip's other automation being auditioned.
TEST(InstrumentInputTests, SelectingAPadOfARouteTheClipLacksAuditionsTheClipsOtherAutomation) {
	Instruments world;
	world.song->setCurrentClip(world.synth_clip);
	view.setActiveModControllableTimelineCounter(world.synth_clip);
	world.song->xZoom[NAVIGATION_CLIP] = 12;
	world.song->xScroll[NAVIGATION_CLIP] = 0;
	ParamDescriptor route;
	route.setToHaveParamAndSource(params::LOCAL_PAN, PatchSource::LFO_GLOBAL_1);
	world.synth_clip->lastSelectedParamID = static_cast<int32_t>(route.data);
	world.synth_clip->lastSelectedParamKind = params::Kind::PATCH_CABLE;
	// The synth's pan steps up at the second pad.
	ParamSet* patched = world.synth_clip->paramManager.getPatchedParamSet();
	AutoParam& pan = patched->params[params::LOCAL_PAN];
	CHECK(pan.setNodeAtPos(0, 0, false) >= 0);
	CHECK(pan.setNodeAtPos(12, 33554432, false) >= 0);
	patched->paramHasAutomationNow(world.synth_clip->paramManager.getPatchedParamSetSummary(), params::LOCAL_PAN);
	automationView.onArrangerView = false;
	automationView.navSysId = NAVIGATION_CLIP;
	automationView.initPadSelection();
	automationView.padSelectionOn = true;
	deluge::gui::setRootUILowLevel(&automationView);

	automationView.padAction(1, 4, 127);
	automationView.padAction(1, 4, 0);
	const int32_t auditioned = pan.getCurrentValue();
	const bool route_created = world.synth_clip->paramManager.getPatchCableSet()->getParam(route.data) != nullptr;
	const std::string selected_misrendered = misrendered({1}, {1});
	automationView.initPadSelection();
	automationView.padSelectionOn = false;
	view.setActiveModControllableTimelineCounter(nullptr);
	world.song->setCurrentClip(nullptr);
	firmware_host::showNoUI();

	LONGS_EQUAL(33554432, auditioned);
	CHECK_FALSE(route_created);
	STRCMP_EQUAL("", selected_misrendered.c_str());
}

// A learned knob's edit creates a route the synth lacks (ParamCollection::setValueFromControl()), and records its
// creation for undo as a clip value change, which keeps the route's polarity. The polarity is then switched from the
// route's menu: undoing the knob's edit removes the route, and redoing it recreates the route with the polarity it had,
// as for a route a gold knob creates.
TEST(InstrumentInputTests, RedoingALearnedKnobsNewRouteRestoresItsPolarity) {
	Instruments world;
	world.song->setCurrentClip(world.synth_clip);
	deluge::gui::setRootUILowLevel(&instrumentClipView);
	ParamDescriptor route;
	route.setToHaveParamAndSource(params::LOCAL_PAN, PatchSource::LFO_GLOBAL_1);
	ParamDescriptor pan;
	pan.setToHaveParamOnly(params::LOCAL_PAN);
	CHECK(world.synth->learnKnob(&world.cable, route, 41, 0, 0, world.song));
	world.synth->midi_knobs.back().relative = true;
	PatchCableSet* cables = world.synth_clip->paramManager.getPatchCableSet();
	auto index = [&] { return cables->getPatchCableIndex(PatchSource::LFO_GLOBAL_1, pan); };
	world.cc(41, 1);
	CHECK(index() != kNoSelection);
	const Polarity created = cables->patchCables[index()].polarity;
	// The route's menu switches its polarity (deluge::gui::menu_item::PatchCableStrength::buttonAction()).
	namespace menu_item = deluge::gui::menu_item;
	soundEditor.currentSound = world.synth;
	soundEditor.currentModControllable = world.synth;
	soundEditor.currentParamManager = &world.synth_clip->paramManager;
	soundEditor.patchingParamSelected = params::LOCAL_PAN;
	menu_item::source_selection::regularMenu.s = PatchSource::LFO_GLOBAL_1;
	auto& menu = menu_item::patch_cable_strength::regularMenu;
	menu.beginSession(nullptr);
	menu.buttonAction(created == Polarity::BIPOLAR ? deluge::hid::button::CV : deluge::hid::button::MIDI, true, false);
	menu.endSession();
	const Polarity chosen = cables->patchCables[index()].polarity;
	soundEditor.currentSound = nullptr;
	soundEditor.currentModControllable = nullptr;
	soundEditor.currentParamManager = nullptr;

	CHECK(actionLogger.revert(BEFORE, false, false));
	const bool undone = index() == kNoSelection;
	const bool redone = actionLogger.revert(AFTER, false, false);
	world.song->setCurrentClip(nullptr);
	firmware_host::showNoUI();

	CHECK(chosen != created);
	CHECK(undone);
	CHECK(redone);
	CHECK(index() != kNoSelection);
	CHECK(cables->patchCables[index()].polarity == chosen);
}

// A drum's gold knob turned on stutter rate in the clip view is undone and redone, as it is in the automation
// editor. An undo needs the drum's clip to find its row again: the clip view edited stutter rate without the clip,
// and undoing froze (E369, a model stack without its clip).
TEST(InstrumentInputTests, ADrumsStutterRateTurnIsUndoneAndRedone) {
	Instruments world;
	world.song->setCurrentClip(world.kit_clip);
	world.kit->selectedDrum = world.drum;
	world.kit_clip->affectEntire = false;
	deluge::gui::setRootUILowLevel(&instrumentClipView);
	view.setActiveModControllableTimelineCounter(world.kit_clip);
	struct Leave {
		Instruments& world;
		~Leave() {
			view.setActiveModControllableTimelineCounter(nullptr);
			world.song->setCurrentClip(nullptr);
			firmware_host::showNoUI();
		}
	} leave{world};
	// The seventh mod button: stutter rate on the top gold knob, portamento on the bottom.
	*world.drum->getModKnobMode() = 6;
	ParamManager& drum_params = world.kit_clip->getNoteRowForDrum(world.drum)->paramManager;
	auto rate = [&] {
		return drum_params.getUnpatchedParamSet()->params[params::UNPATCHED_STUTTER_RATE].getCurrentValue();
	};
	const int32_t before = rate();
	instrumentClipView.modEncoderAction(1, 5);
	const int32_t turned = rate();
	// Back undoes the turn, and shift and back redo it.
	Buttons::buttonAction(deluge::hid::button::BACK, true, false);
	Buttons::buttonAction(deluge::hid::button::BACK, false, false);
	const int32_t undone = rate();
	Buttons::buttonAction(deluge::hid::button::SHIFT, true, false);
	Buttons::buttonAction(deluge::hid::button::BACK, true, false);
	Buttons::buttonAction(deluge::hid::button::BACK, false, false);
	Buttons::buttonAction(deluge::hid::button::SHIFT, false, false);

	CHECK(turned != before);
	LONGS_EQUAL(before, undone);
	LONGS_EQUAL(turned, rate());
}

namespace {
// The synth's clip records, during playback: a control's edit records automation, rather than editing the clip
// value (ParamCollection::controlsEditClipValue()).
class SynthRecording {
public:
	explicit SynthRecording(Instruments& world) {
		currentPlaybackMode = &session;
		playbackHandler.playbackState = PLAYBACK_CLOCK_INTERNAL_ACTIVE;
		// Playback sets each clip's position as it starts (Clip::setPos()); a clip's constructor leaves it unset.
		world.synth_clip->lastProcessedPos = 0;
		playbackHandler.recording = RecordingMode::NORMAL;
		playbackHandler.ticksLeftInCountIn = 0;
		world.synth_clip->activeIfNoSolo = true;
		world.synth_clip->armedForRecording = true;
	}
	~SynthRecording() {
		playbackHandler.playbackState = 0;
		playbackHandler.recording = RecordingMode::OFF;
	}
	SynthRecording(const SynthRecording&) = delete;
	SynthRecording& operator=(const SynthRecording&) = delete;
	SynthRecording(SynthRecording&&) = delete;
	SynthRecording& operator=(SynthRecording&&) = delete;
};

bool stutterRateIsAutomated(Instruments const& world) {
	return world.synth_clip->paramManager.getUnpatchedParamSet()->params[params::UNPATCHED_STUTTER_RATE].isAutomated();
}
} // namespace

// Stutter rate's gold knob turned in the clip view while the clip records records automation, as any parameter's
// does.
TEST(InstrumentInputTests, StutterRateTurnedWhileRecordingIsAutomated) {
	Instruments world;
	world.song->setCurrentClip(world.synth_clip);
	deluge::gui::setRootUILowLevel(&instrumentClipView);
	view.setActiveModControllableTimelineCounter(world.synth_clip);
	struct Leave {
		Instruments& world;
		~Leave() {
			view.setActiveModControllableTimelineCounter(nullptr);
			world.song->setCurrentClip(nullptr);
			firmware_host::showNoUI();
		}
	} leave{world};
	// The seventh mod button: stutter rate on the top gold knob, portamento on the bottom.
	*world.synth->getModKnobMode() = 6;
	auto rate = [&] {
		return world.synth_clip->paramManager.getUnpatchedParamSet()
		    ->params[params::UNPATCHED_STUTTER_RATE]
		    .getCurrentValue();
	};
	const int32_t before = rate();
	bool automated = false;
	{
		SynthRecording recording(world);
		instrumentClipView.modEncoderAction(1, 5);
		automated = stutterRateIsAutomated(world);
	}

	CHECK(rate() != before);
	CHECK(automated);
}

// One relative CC is learned to the synth and to the kit's drum. The synth's clip records, so its edit is made as
// the CC arrives during a song's write; the drum's waits. Each is made once: handling the message again for the
// drum, once the song is written, passes over the synth.
TEST(InstrumentInputTests, ARecordingSynthsEditIsntMadeAgainForAKitWhichWaited) {
	Instruments world;
	world.learn(*world.synth, 31, params::LOCAL_PAN, true);
	world.learn(*world.drum, 31, params::LOCAL_PAN, true);
	world.cc(31, 1);
	const int32_t step = world.ofSynth(params::LOCAL_PAN);
	CHECK(step > 0);
	LONGS_EQUAL(step, world.ofDrum(params::LOCAL_PAN));

	currentPlaybackMode = &session;
	playbackHandler.playbackState = PLAYBACK_CLOCK_INTERNAL_ACTIVE;
	// Playback sets each clip's position as it starts (Clip::setPos()); a clip's constructor leaves it unset.
	world.synth_clip->lastProcessedPos = 0;
	world.kit_clip->lastProcessedPos = 0;
	playbackHandler.recording = RecordingMode::NORMAL;
	playbackHandler.ticksLeftInCountIn = 0;
	world.synth_clip->activeIfNoSolo = true;
	world.synth_clip->armedForRecording = true;
	world.kit_clip->armedForRecording = false;
	int32_t synth_during = 0;
	int32_t drum_during = 0;
	{
		Output::SongWrite writing(world.song);
		world.cc(31, 1);
		synth_during = world.ofSynth(params::LOCAL_PAN);
		drum_during = world.ofDrum(params::LOCAL_PAN);
	}
	const int32_t synth_after = world.ofSynth(params::LOCAL_PAN);
	const int32_t drum_after = world.ofDrum(params::LOCAL_PAN);
	playbackHandler.playbackState = 0;
	playbackHandler.recording = RecordingMode::OFF;

	LONGS_EQUAL(2 * step, synth_during);
	LONGS_EQUAL(step, drum_during);
	LONGS_EQUAL(2 * step, synth_after);
	LONGS_EQUAL(2 * step, drum_after);
}

// What the dispatch decided as a message arrived is kept with it while a song is written, and holds when the message
// is handled again once the song is written, whatever has changed since. Each test below changes something in between.

// A relative knob turned on the last tick of a count-in waits, as nothing records yet. By the time it's handled the
// count-in has ended and the synth's clip records: the knob's edit is made all the same, a step of its clip value as
// it would have been as it arrived, rather than passed over as one recorded then.
TEST(InstrumentInputTests, AKnobTurnedAsACountInEndsDuringASongWriteIsMadeOnce) {
	Instruments world;
	world.learn(*world.synth, 31, params::LOCAL_PAN, true);
	world.cc(31, 1);
	const int32_t step = world.ofSynth(params::LOCAL_PAN);
	CHECK(step > 0);
	currentPlaybackMode = &session;
	playbackHandler.playbackState = PLAYBACK_CLOCK_INTERNAL_ACTIVE;
	world.synth_clip->lastProcessedPos = 0;
	world.synth_clip->activeIfNoSolo = true;
	world.synth_clip->armedForRecording = true;
	playbackHandler.recording = RecordingMode::NORMAL;
	playbackHandler.ticksLeftInCountIn = 1;
	int32_t during = 0;
	{
		Output::SongWrite writing(world.song);
		world.cc(31, 1);
		during = world.ofSynth(params::LOCAL_PAN);
		playbackHandler.ticksLeftInCountIn = 0;
	}
	const int32_t after = world.ofSynth(params::LOCAL_PAN);
	const bool recorded = world.synth_clip->paramManager.getPatchedParamSet()->params[params::LOCAL_PAN].isAutomated();
	playbackHandler.playbackState = 0;
	playbackHandler.recording = RecordingMode::OFF;
	currentPlaybackMode = nullptr;

	LONGS_EQUAL(step, during);
	LONGS_EQUAL(2 * step, after);
	CHECK_FALSE(recorded);
}

// The song's tempo has absolute automation: a knob's edit of it is made as live input, which records once
// arrangement recording does (hasAbsoluteAutomation()). A tempo knob turned on the last tick of a count-in waits for
// a song's write, and is handled once the count-in has ended: it changes the tempo and records nothing, as it would
// have as it arrived.
TEST(InstrumentInputTests, ATempoKnobTurnedAsACountInEndsDuringASongWriteRecordsNothing) {
	Instruments world;
	ParamManager& manager = world.song->paramManager;
	CHECK(manager.setupUnpatched() == Error::NONE);
	GlobalEffectable::initParams(&manager);
	CHECK(world.song->globalEffectable.bindPresetValues(&manager));
	world.learn(world.song->globalEffectable, 33, params::UNPATCHED_START + params::UNPATCHED_TEMPO);
	AutoParam& tempo = manager.getUnpatchedParamSet()->params[params::UNPATCHED_TEMPO];
	const int32_t before = tempo.getCurrentValue();
	currentPlaybackMode = &session;
	playbackHandler.playbackState = PLAYBACK_CLOCK_INTERNAL_ACTIVE;
	playbackHandler.recording = RecordingMode::ARRANGEMENT;
	playbackHandler.ticksLeftInCountIn = 1;
	{
		Output::SongWrite writing(world.song);
		world.cc(33, 100);
		playbackHandler.ticksLeftInCountIn = 0;
	}
	const int32_t after = tempo.getCurrentValue();
	const bool recorded = tempo.isAutomated();
	playbackHandler.playbackState = 0;
	playbackHandler.recording = RecordingMode::OFF;
	currentPlaybackMode = nullptr;

	CHECK(after != before);
	CHECK_FALSE(recorded);
}

// The synth's clip records a relative CC as it arrives, and the kit's drum, learned to the same CC, waits. The synth's
// clip is disarmed before the write ends: handled again for the drum, the message still passes over the synth, which
// made its edit as it arrived.
TEST(InstrumentInputTests, AClipDisarmedDuringASongWriteIsntEditedAgain) {
	Instruments world;
	world.learn(*world.synth, 31, params::LOCAL_PAN, true);
	world.learn(*world.drum, 31, params::LOCAL_PAN, true);
	world.cc(31, 1);
	const int32_t step = world.ofSynth(params::LOCAL_PAN);
	currentPlaybackMode = &session;
	playbackHandler.playbackState = PLAYBACK_CLOCK_INTERNAL_ACTIVE;
	world.synth_clip->lastProcessedPos = 0;
	world.kit_clip->lastProcessedPos = 0;
	world.synth_clip->activeIfNoSolo = true;
	world.synth_clip->armedForRecording = true;
	world.kit_clip->armedForRecording = false;
	playbackHandler.recording = RecordingMode::NORMAL;
	playbackHandler.ticksLeftInCountIn = 0;
	{
		Output::SongWrite writing(world.song);
		world.cc(31, 1);
		world.synth_clip->armedForRecording = false;
	}
	const int32_t synth_after = world.ofSynth(params::LOCAL_PAN);
	const int32_t drum_after = world.ofDrum(params::LOCAL_PAN);
	playbackHandler.playbackState = 0;
	playbackHandler.recording = RecordingMode::OFF;
	currentPlaybackMode = nullptr;

	LONGS_EQUAL(2 * step, synth_after);
	LONGS_EQUAL(2 * step, drum_after);
}

// MIDI Follow's feedback filter takes a CC arriving within a second of the value it sent for that CC for the
// controller's echo, and ignores it. The kit's drum, learned to the same CC, waits for a song's write, which ends
// after the second has passed: handled again for the drum, the message is still the echo MIDI Follow ignored, so the
// synth's pan isn't moved (MidiFollow::isFeedbackEcho()).
TEST(InstrumentInputTests, AMidiFollowEchoIgnoredDuringASongWriteIsntTakenForAnEditLater) {
	Instruments world;
	constexpr uint8_t cc = 20;
	FollowMapping pan(cc, params::LOCAL_PAN);
	world.follow(kFollowA, 5);
	world.song->setCurrentClip(world.synth_clip);
	world.learn(*world.drum, cc, params::LOCAL_PAN, false, 5);
	const MIDIFollowFeedbackChannelType feedback = midiEngine.midiFollowFeedbackChannelType;
	const bool filter = midiEngine.midiFollowFeedbackFilter;
	const uint32_t start = AudioEngine::audioSampleTimer;
	midiEngine.midiFollowFeedbackChannelType = MIDIFollowFeedbackChannelType::A;
	midiEngine.midiFollowFeedbackFilter = true;
	// Feedback sent the CC's value just under a second before it arrives.
	AudioEngine::audioSampleTimer = 2 * kSampleRate;
	midiFollow.timeLastCCSent[cc] = AudioEngine::audioSampleTimer;
	AudioEngine::audioSampleTimer += kSampleRate - 1;
	const int32_t synth_before = world.ofSynth(params::LOCAL_PAN);
	{
		Output::SongWrite writing(world.song);
		world.cc(cc, 100, 5);
		AudioEngine::audioSampleTimer += 2;
	}
	const int32_t synth_after = world.ofSynth(params::LOCAL_PAN);
	const int32_t drum_after = world.ofDrum(params::LOCAL_PAN);
	midiEngine.midiFollowFeedbackChannelType = feedback;
	midiEngine.midiFollowFeedbackFilter = filter;
	midiFollow.timeLastCCSent[cc] = 0;
	AudioEngine::audioSampleTimer = start;
	world.song->setCurrentClip(nullptr);

	LONGS_EQUAL(synth_before, synth_after);
	CHECK(drum_after != 0);
}

// A knob turned during a count-in waits for a song's write, while one turned once the clip records doesn't. Without a
// save the first sets the clip value and the second records automation from it; with the write spanning both, the
// first is made when the clip begins recording, before the second, so the clip plays back the same either way rather
// than the recorded curve moved by the clip value set after it.
TEST(InstrumentInputTests, AnEditWaitingForAClipIsMadeBeforeTheClipRecordsDuringASongWrite) {
	auto run = [](bool save) {
		Instruments world;
		world.learn(*world.synth, 31, params::LOCAL_PAN);
		currentPlaybackMode = &session;
		playbackHandler.playbackState = PLAYBACK_CLOCK_INTERNAL_ACTIVE;
		world.synth_clip->lastProcessedPos = 0;
		world.synth_clip->activeIfNoSolo = true;
		world.synth_clip->armedForRecording = true;
		playbackHandler.recording = RecordingMode::NORMAL;
		playbackHandler.ticksLeftInCountIn = 1;
		std::optional<Output::SongWrite> writing;
		if (save) {
			writing.emplace(world.song);
		}
		world.cc(31, 80);
		playbackHandler.ticksLeftInCountIn = 0;
		world.cc(31, 100);
		writing.reset();
		AutoParam& pan = world.synth_clip->paramManager.getPatchedParamSet()->params[params::LOCAL_PAN];
		const std::array<int32_t, 2> result{pan.getClipValue(), pan.getValueAtPos(0, 96)};
		const bool recorded = pan.isAutomated();
		playbackHandler.playbackState = 0;
		playbackHandler.recording = RecordingMode::OFF;
		currentPlaybackMode = nullptr;
		CHECK(recorded);
		return result;
	};
	const std::array<int32_t, 2> without_save = run(false);
	const std::array<int32_t, 2> with_save = run(true);
	LONGS_EQUAL(without_save[0], with_save[0]);
	LONGS_EQUAL(without_save[1], with_save[1]);
}

// Knobs turned during a count-in, and again once their clips record, with Track Link off and on, as a song is saved:
// the input arrives where the writer runs the card routine, before the outputs' baselines are written. Each knob is
// learned to a different kind of parameter of a synth, a kit and an audio output. Both settings play the same with
// the save as without. The song saved holds each baseline, and each clip which didn't record, as they were when the
// save began, while each clip which recorded holds the value it plays, so its curve loads as recorded. A MIDI clip's
// CC, which input doesn't edit as a parameter, is saved as it is.
TEST(InstrumentInputTests, KnobsTurnedDuringACountInAsASongSavesAreTheSameWithTrackLinkOffAndOn) {
	enum class Owner : uint8_t { SYNTH, DRUM, KIT, AUDIO };
	struct Lane {
		const char* name;
		Owner owner;
		params::Kind kind;
		// The patched or unpatched parameter, or a route's destination.
		int32_t param;
		PatchSource source = PatchSource::NONE;
	};
	const std::array<Lane, 10> lanes{{
	    {"synth pan", Owner::SYNTH, params::Kind::PATCHED, params::LOCAL_PAN},
	    {"synth filter", Owner::SYNTH, params::Kind::PATCHED, params::LOCAL_LPF_FREQ},
	    {"synth portamento", Owner::SYNTH, params::Kind::UNPATCHED_SOUND, params::UNPATCHED_PORTAMENTO},
	    {"synth velocity to volume", Owner::SYNTH, params::Kind::PATCH_CABLE, params::LOCAL_VOLUME,
	     PatchSource::VELOCITY},
	    {"drum pan", Owner::DRUM, params::Kind::PATCHED, params::LOCAL_PAN},
	    {"drum velocity to volume", Owner::DRUM, params::Kind::PATCH_CABLE, params::LOCAL_VOLUME,
	     PatchSource::VELOCITY},
	    {"kit pan", Owner::KIT, params::Kind::UNPATCHED_GLOBAL, params::UNPATCHED_PAN},
	    {"kit filter", Owner::KIT, params::Kind::UNPATCHED_GLOBAL, params::UNPATCHED_LPF_FREQ},
	    {"audio pan", Owner::AUDIO, params::Kind::UNPATCHED_GLOBAL, params::UNPATCHED_PAN},
	    {"audio reverb", Owner::AUDIO, params::Kind::UNPATCHED_GLOBAL, params::UNPATCHED_REVERB_SEND_AMOUNT},
	}};
	constexpr uint8_t kFirstCc = 20;
	constexpr uint8_t kMidiCc = 74;
	auto route_id = [](const Lane& lane) {
		ParamDescriptor descriptor;
		descriptor.setToHaveParamAndSource(lane.param, lane.source);
		return static_cast<int32_t>(descriptor.data);
	};
	auto param_of = [&](ParamManager& manager, const Lane& lane) -> AutoParam& {
		if (lane.kind == params::Kind::PATCHED) {
			return manager.getPatchedParamSet()->params[lane.param];
		}
		if (lane.kind == params::Kind::PATCH_CABLE) {
			PatchCableSet& cables = *manager.getPatchCableSet();
			ParamDescriptor destination;
			destination.setToHaveParamOnly(lane.param);
			uint8_t c = cables.getPatchCableIndex(lane.source, destination);
			CHECK(c < cables.numPatchCables);
			return cables.patchCables[std::min<uint8_t>(c, kMaxNumPatchCables - 1)].param;
		}
		return manager.getUnpatchedParamSet()->params[lane.param];
	};
	auto baseline_of = [&](const ModControllableAudio& owner, const Lane& lane) {
		if (lane.kind != params::Kind::PATCH_CABLE) {
			return owner.getPresetValue(lane.kind, lane.param);
		}
		const PatchCablePresetValues& table = owner.getPresetPatchCableValues();
		for (const auto& entry : std::span(table.entries).first(table.count)) {
			if (entry.id == static_cast<uint32_t>(route_id(lane))) {
				return entry.value;
			}
		}
		return int32_t{0};
	};
	struct Values {
		int32_t clip_value = 0;
		int32_t played = 0;
		bool automated = false;
	};
	auto values_of = [](AutoParam& param) {
		return Values{param.getClipValue(), param.getValueAtPos(0, 96), param.isAutomated()};
	};
	struct Result {
		std::array<Values, 10> live{};
		std::array<Values, 10> saved{};
		std::array<int32_t, 10> baseline_before{};
		std::array<int32_t, 10> baseline_saved{};
		std::array<int32_t, 10> other_before{};
		std::array<int32_t, 10> other_saved{};
		int32_t midi_before = 0;
		int32_t midi_saved = 0;
		bool turned_before_outputs = false;
	};
	auto run = [&](bool linked, bool save) {
		Result result;
		Instruments world;
		InstrumentClip* other = world.addSynthClip();
		InstrumentClip* midi_clip = world.addMidiClip();
		auto* midi_param = midi_clip->paramManager.getMIDIParamCollection()->params.getOrCreateParamFromCC(kMidiCc);
		CHECK(midi_param != nullptr);
		midi_param->clipValue.setValue(5 << 24);
		result.midi_before = midi_param->clipValue.getValue();
		for (Output* output :
		     {static_cast<Output*>(world.synth), static_cast<Output*>(world.kit), static_cast<Output*>(world.audio)}) {
			firmware_host::setTrackLink(*output, linked);
		}
		auto owner_of = [&](const Lane& lane) -> ModControllableAudio& {
			switch (lane.owner) {
			case Owner::SYNTH:
				return *world.synth;
			case Owner::DRUM:
				return *world.drum;
			case Owner::KIT:
				return *world.kit;
			case Owner::AUDIO:
				break;
			}
			return *world.audio;
		};
		auto manager_of = [&](const Lane& lane) -> ParamManager& {
			switch (lane.owner) {
			case Owner::SYNTH:
				return world.synth_clip->paramManager;
			case Owner::DRUM:
				return world.row->paramManager;
			case Owner::KIT:
				return world.kit_clip->paramManager;
			case Owner::AUDIO:
				break;
			}
			return world.audio_clip->paramManager;
		};
		for (size_t i = 0; i < lanes.size(); ++i) {
			const Lane& lane = lanes[i];
			ParamDescriptor descriptor;
			if (lane.kind == params::Kind::PATCH_CABLE) {
				descriptor.setToHaveParamAndSource(lane.param, lane.source);
			}
			else {
				descriptor.setToHaveParamOnly(
				    lane.kind == params::Kind::PATCHED ? lane.param : params::UNPATCHED_START + lane.param);
			}
			auto cc = static_cast<uint8_t>(kFirstCc + i);
			CHECK(owner_of(lane).learnKnob(&world.cable, descriptor, cc, 0, 0, world.song));
			owner_of(lane).midi_knobs.back().relative = false;
			result.baseline_before[i] = baseline_of(owner_of(lane), lane);
			if (lane.owner == Owner::SYNTH) {
				result.other_before[i] = param_of(other->paramManager, lane).getClipValue();
			}
		}
		currentPlaybackMode = &session;
		playbackHandler.playbackState = PLAYBACK_CLOCK_INTERNAL_ACTIVE;
		for (Clip* clip : {static_cast<Clip*>(world.synth_clip), static_cast<Clip*>(world.kit_clip),
		                   static_cast<Clip*>(world.audio_clip)}) {
			clip->lastProcessedPos = 0;
			clip->activeIfNoSolo = true;
			clip->armedForRecording = true;
		}
		playbackHandler.recording = RecordingMode::NORMAL;
		playbackHandler.ticksLeftInCountIn = 1;
		auto turn_knobs = [&] {
			for (size_t i = 0; i < lanes.size(); ++i) {
				world.cc(static_cast<uint8_t>(kFirstCc + i), static_cast<uint8_t>(70 + i));
			}
			playbackHandler.ticksLeftInCountIn = 0;
			for (size_t i = 0; i < lanes.size(); ++i) {
				world.cc(static_cast<uint8_t>(kFirstCc + i), static_cast<uint8_t>(110 - i));
			}
		};
		std::string text;
		if (save) {
			int32_t turned_at = -1;
			text = saveWhile(*world.song, [&] {
				if (turned_at < 0) {
					turned_at = smSerializer.bytesWritten();
					turn_knobs();
				}
			});
			result.turned_before_outputs = turned_at >= 0 && std::cmp_less(turned_at, text.find("<instruments"));
		}
		else {
			turn_knobs();
		}
		for (size_t i = 0; i < lanes.size(); ++i) {
			result.live[i] = values_of(param_of(manager_of(lanes[i]), lanes[i]));
		}
		playbackHandler.playbackState = 0;
		playbackHandler.recording = RecordingMode::OFF;
		currentPlaybackMode = nullptr;
		if (!save) {
			return result;
		}
		Loaded loaded(text);
		auto* kit = static_cast<Kit*>(loaded.kitClip()->output);
		auto* drum = static_cast<SoundDrum*>(loaded.row()->drum);
		auto* audio = static_cast<AudioOutput*>(loaded.audioClip()->output);
		for (size_t i = 0; i < lanes.size(); ++i) {
			const Lane& lane = lanes[i];
			ModControllableAudio* owner = loaded.synth();
			ParamManager* manager = &loaded.synthParams();
			if (lane.owner == Owner::DRUM) {
				owner = drum;
				manager = &loaded.row()->paramManager;
			}
			else if (lane.owner == Owner::KIT) {
				owner = kit;
				manager = &loaded.kitClip()->paramManager;
			}
			else if (lane.owner == Owner::AUDIO) {
				owner = audio;
				manager = &loaded.audioClip()->paramManager;
			}
			result.saved[i] = values_of(param_of(*manager, lane));
			result.baseline_saved[i] = baseline_of(*owner, lane);
			if (lane.owner == Owner::SYNTH) {
				result.other_saved[i] = param_of(loaded.synthParams(1), lane).getClipValue();
			}
		}
		auto* saved_midi = loaded.clip(OutputType::MIDI_OUT)->paramManager.getMIDIParamCollection();
		auto* saved_cc = saved_midi != nullptr ? saved_midi->params.getParamFromCC(kMidiCc) : nullptr;
		CHECK(saved_cc != nullptr);
		result.midi_saved = saved_cc != nullptr ? saved_cc->clipValue.getValue() : 0;
		return result;
	};
	for (bool linked : {false, true}) {
		const Result without = run(linked, false);
		const Result with = run(linked, true);
		CHECK(with.turned_before_outputs);
		LONGS_EQUAL(with.midi_before, with.midi_saved);
		for (size_t i = 0; i < lanes.size(); ++i) {
			CHECK(without.live[i].automated);
			CHECK(with.live[i].automated);
			CHECK(with.saved[i].automated);
			LONGS_EQUAL(without.live[i].clip_value, with.live[i].clip_value);
			LONGS_EQUAL(without.live[i].played, with.live[i].played);
			LONGS_EQUAL(with.live[i].clip_value, with.saved[i].clip_value);
			LONGS_EQUAL(with.live[i].played, with.saved[i].played);
			LONGS_EQUAL(with.baseline_before[i], with.baseline_saved[i]);
			LONGS_EQUAL(with.other_before[i], with.other_saved[i]);
		}
	}
}

// One relative CC is learned to the synth, whose clip arrangement recording records, and to the kit's drum, which
// waits for a song's write. The CC's edit records into the take arrangement recording makes of the synth's clip as it
// arrives. Handled again for the drum once the song is written, the message finds the take as the synth's active clip,
// and passes over it as the clip it was recorded from, so the take moves one step, not two.
TEST(InstrumentInputTests, AnArrangementTakesFirstEditIsntMadeAgainForAKitWhichWaited) {
	Instruments world;
	world.learn(*world.synth, 31, params::LOCAL_PAN, true);
	world.learn(*world.drum, 31, params::LOCAL_PAN, true);
	world.synth_clip->activeIfNoSolo = true;
	world.synth_clip->armedForRecording = true;
	world.synth_clip->lastProcessedPos = 0;
	world.synth_clip->repeatCount = 0;
	world.kit_clip->activeIfNoSolo = false;
	world.kit_clip->armedForRecording = false;
	world.kit_clip->lastProcessedPos = 0;
	CHECK(world.song->placeFirstInstancesOfActiveClips(0) == Error::NONE);
	// Playback running on the internal clock, at the start of the arrangement.
	currentPlaybackMode = &session;
	playbackHandler.playbackState = PLAYBACK_CLOCK_INTERNAL_ACTIVE | PLAYBACK_SWITCHED_ON;
	playbackHandler.nextTimerTickScheduled = 1;
	playbackHandler.lastTimerTickActioned = 0;
	playbackHandler.lastSwungTickActioned = 0;
	playbackHandler.timeLastTimerTickBig = static_cast<uint64_t>(AudioEngine::audioSampleTimer) << 32;
	playbackHandler.swungTicksTilNextEvent = INT32_MAX;
	playbackHandler.recording = RecordingMode::ARRANGEMENT;
	playbackHandler.ticksLeftInCountIn = 0;
	AutoParam* take_pan = nullptr;
	int32_t recorded = 0;
	{
		Output::SongWrite writing(world.song);
		world.cc(31, 1);
		CHECK(world.song->arrangementOnlyClips.getNumElements() == 1);
		Clip* take = world.song->arrangementOnlyClips.getClipAtIndex(0);
		take_pan = &take->paramManager.getPatchedParamSet()->params[params::LOCAL_PAN];
		recorded = take_pan->getCurrentValue();
	}
	const int32_t take_after = take_pan->getValueAtPos(0, 96);
	const int32_t drum_after = world.ofDrum(params::LOCAL_PAN);
	playbackHandler.playbackState = 0;
	playbackHandler.nextTimerTickScheduled = 0;
	playbackHandler.recording = RecordingMode::OFF;
	currentPlaybackMode = nullptr;

	CHECK(recorded > 0);
	LONGS_EQUAL(recorded, take_after);
	LONGS_EQUAL(recorded, drum_after);
}

// What a message does as it arrives, apart from editing a parameter, is done then, during a song's write or not.
// When the message is handled again for an edit which waited, only that edit is made. Each test below has the
// message kept for an edit, and something move on before the write ends, so a second handling would show.

// A synth uses the mod wheel on its own channel as it arrives (PlaybackHandler::offerReceivedCCToParams() offers
// each output the CC). An audio output's knob learned to the same CC waits. Before the write ends another
// controller moves the wheel on: handling the first message again mustn't move it back.
TEST(InstrumentInputTests, AnInstrumentsOwnUseOfACCIsntRepeatedForAnEditWhichWaited) {
	Instruments world;
	constexpr uint8_t channel = 3;
	world.synth->midiInput.channelOrZone = channel;
	world.learn(*world.audio, kModWheel, kPan, false, channel);
	{
		Output::SongWrite writing(world.song);
		world.cc(kModWheel, 100, channel);
		LONGS_EQUAL(Instruments::wheelAt(100), world.modWheel());
		LONGS_EQUAL(0, world.ofAudio(params::UNPATCHED_PAN));
		Instruments::ccFrom(world.other, kModWheel, 20, channel);
		LONGS_EQUAL(Instruments::wheelAt(20), world.modWheel());
	}
	CHECK(world.ofAudio(params::UNPATCHED_PAN) != 0);
	LONGS_EQUAL(Instruments::wheelAt(20), world.modWheel());
}

// MIDI Follow passes a CC on its channel to the current clip's instrument once it has edited the parameter mapped
// to it. Here the mod wheel is mapped to pan: the pan's edit waits, the wheel is used as it arrives, and it isn't
// used again when the message comes back for the pan.
TEST(InstrumentInputTests, MidiFollowsPassToTheInstrumentIsntRepeated) {
	Instruments world;
	FollowMapping wheel_to_pan(kModWheel, params::LOCAL_PAN);
	world.follow(kFollowA, 5);
	world.song->setCurrentClip(world.synth_clip);
	constexpr uint8_t own_channel = 3;
	world.synth->midiInput.channelOrZone = own_channel;
	{
		Output::SongWrite writing(world.song);
		world.cc(kModWheel, 100, 5);
		LONGS_EQUAL(Instruments::wheelAt(100), world.modWheel());
		LONGS_EQUAL(0, world.ofSynth(params::LOCAL_PAN));
		// On the synth's own channel, which MIDI Follow doesn't take: nothing waits for this one.
		world.cc(kModWheel, 20, own_channel);
		LONGS_EQUAL(Instruments::wheelAt(20), world.modWheel());
	}
	CHECK(world.ofSynth(params::LOCAL_PAN) != 0);
	LONGS_EQUAL(Instruments::wheelAt(20), world.modWheel());
}

// The same through a Track channel, which passes the CC to its output's instrument too.
TEST(InstrumentInputTests, AMidiFollowTrackChannelsPassToTheInstrumentIsntRepeated) {
	Instruments world;
	FollowMapping wheel_to_pan(kModWheel, params::LOCAL_PAN);
	const uint8_t track = synthsTrackChannel(world);
	constexpr uint8_t own_channel = 3;
	world.synth->midiInput.channelOrZone = own_channel;
	const int32_t pan_before = world.ofSynth(params::LOCAL_PAN);
	{
		Output::SongWrite writing(world.song);
		world.cc(kModWheel, 100, track);
		LONGS_EQUAL(Instruments::wheelAt(100), world.modWheel());
		LONGS_EQUAL(pan_before, world.ofSynth(params::LOCAL_PAN));
		world.cc(kModWheel, 20, own_channel);
		LONGS_EQUAL(Instruments::wheelAt(20), world.modWheel());
	}
	CHECK(world.ofSynth(params::LOCAL_PAN) != pan_before);
	LONGS_EQUAL(Instruments::wheelAt(20), world.modWheel());
}

// A Track channel's mute CC toggles its output's clip as it arrives (Session::toggleClipStatus()). An audio
// output's knob learned to the same CC on that channel waits. The clip is toggled once: handled again for the
// knob, the message would toggle it back.
TEST(InstrumentInputTests, AMidiFollowTrackMuteIsntRepeatedForAnEditWhichWaited) {
	Instruments world;
	const uint8_t track = synthsTrackChannel(world);
	world.learn(*world.audio, kTrackMute, kPan, false, track);
	const bool playing_before = world.synth_clip->activeIfNoSolo;

	// Outside a write the CC toggles the clip each time.
	world.cc(kTrackMute, 127, track);
	CHECK(world.synth_clip->activeIfNoSolo != playing_before);
	world.cc(kTrackMute, 127, track);
	CHECK(world.synth_clip->activeIfNoSolo == playing_before);
	const int32_t pan_before = world.ofAudio(params::UNPATCHED_PAN);
	{
		Output::SongWrite writing(world.song);
		world.cc(kTrackMute, 100, track);
		CHECK(world.synth_clip->activeIfNoSolo != playing_before);
		LONGS_EQUAL(pan_before, world.ofAudio(params::UNPATCHED_PAN));
	}
	CHECK(world.ofAudio(params::UNPATCHED_PAN) != pan_before);
	CHECK(world.synth_clip->activeIfNoSolo != playing_before);
}

// A Track channel's solo CC solos its output's clip as it arrives (Session::soloClipAction()), and a second one
// takes the solo off. It isn't done again for a knob which waited.
TEST(InstrumentInputTests, AMidiFollowTrackSoloIsntRepeatedForAnEditWhichWaited) {
	Instruments world;
	const uint8_t track = synthsTrackChannel(world);
	world.learn(*world.audio, kTrackSolo, kPan, false, track);
	CHECK_FALSE(world.synth_clip->soloingInSessionMode);

	world.cc(kTrackSolo, 127, track);
	CHECK(world.synth_clip->soloingInSessionMode);
	world.cc(kTrackSolo, 127, track);
	CHECK_FALSE(world.synth_clip->soloingInSessionMode);
	const int32_t pan_before = world.ofAudio(params::UNPATCHED_PAN);
	{
		Output::SongWrite writing(world.song);
		world.cc(kTrackSolo, 100, track);
		CHECK(world.synth_clip->soloingInSessionMode);
		LONGS_EQUAL(pan_before, world.ofAudio(params::UNPATCHED_PAN));
	}
	CHECK(world.ofAudio(params::UNPATCHED_PAN) != pan_before);
	CHECK(world.synth_clip->soloingInSessionMode);
}

// A clip added to the arrangement while its song is written, e.g. the clone arrangement recording makes of a clip a
// learned edit arrives for (Clip::possiblyCloneForArrangementRecording()), goes after the clips already there. They
// keep the positions their instances are written with (Song::setupClipIndexesForSaving()).
TEST(InstrumentInputTests, AClipAddedToTheArrangementDuringASongWriteGoesAfterTheOthers) {
	Instruments world;
	ClipArray& clips = world.song->arrangementOnlyClips;
	InstrumentClip* first = world.addArrangementClip();
	InstrumentClip* second = world.addArrangementClip();
	CHECK(clips.getClipAtIndex(0) == second);
	CHECK(clips.getClipAtIndex(1) == first);
	{
		Output::SongWrite writing(world.song);
		InstrumentClip* during = world.addArrangementClip();
		CHECK(clips.getClipAtIndex(0) == second);
		CHECK(clips.getClipAtIndex(1) == first);
		CHECK(clips.getClipAtIndex(2) == during);
		LONGS_EQUAL(2, during->indexForSaving);
	}
	InstrumentClip* after = world.addArrangementClip();
	CHECK(clips.getClipAtIndex(0) == after);
}

// A song goes on after one of its kit rows, clips or instruments is removed. The removed thing's parameters go to
// the song's backups (Song::backUpParamManager()), and whatever next plays that drum or instrument takes them from
// there, bound to its owner's baselines again. Each test below runs with Track Link off and on, and ends with the
// song destroyed and nothing left allocated.

// Parameters given to a new instrument's clip, a new drum's row and a new audio clip are bound to that owner's
// baselines, by the firmware's own check (ModControllable::isBoundToPresetValues()).
TEST(InstrumentInputTests, ANewInstrumentsParametersAreBoundToItsBaselines) {
	Instruments world;
	CHECK(world.synth->isBoundToPresetValues(&world.synth_clip->paramManager));
	CHECK(world.kit->isBoundToPresetValues(&world.kit_clip->paramManager));
	CHECK(world.drum->isBoundToPresetValues(&world.row->paramManager));
	CHECK(world.audio->isBoundToPresetValues(&world.audio_clip->paramManager));
	CHECK(world.backupsAreBound());
}

// A kit row is deleted (InstrumentClip::deleteNoteRow()). Its drum stays in the kit, and when a row is given the
// drum again (NoteRow::setDrum()) the drum's parameters come back as they were, and its knob turns them.
TEST(InstrumentInputTests, ADeletedKitRowsDrumGetsItsParametersBack) {
	for (bool linked : {false, true}) {
		Instruments world;
		firmware_host::setTrackLink(*world.kit, linked);
		world.learn(*world.drum, 21, params::LOCAL_PAN);
		world.cc(21, 100);
		const int32_t set = world.shownByDrum(params::LOCAL_PAN);
		CHECK(set != 0);
		const int32_t backups_before = world.backups();

		std::array<char, MODEL_STACK_MAX_SIZE> memory{};
		auto* kit_stack = world.stack(memory)->addTimelineCounter(world.kit_clip);
		world.kit_clip->deleteNoteRow(kit_stack, 0);
		LONGS_EQUAL(0, world.kit_clip->noteRows.getNumElements());
		LONGS_EQUAL(backups_before + 1, world.backups());
		CHECK(world.backupsAreBound());
		// With no row, the drum's knob has nothing to turn.
		world.cc(21, 30);

		world.row = world.kit_clip->noteRows.insertNoteRowAtIndex(0);
		CHECK(world.row != nullptr);
		world.row->setDrum(world.drum, world.kit, kit_stack->addNoteRow(0, world.row), nullptr, nullptr);
		LONGS_EQUAL(backups_before, world.backups());
		CHECK(world.drum->isBoundToPresetValues(&world.row->paramManager));
		LONGS_EQUAL(set, world.shownByDrum(params::LOCAL_PAN));
		world.cc(21, 64);
		LONGS_EQUAL(0, world.shownByDrum(params::LOCAL_PAN));
	}
}

// A second clip of a kit gets a row for a drum the first clip has: its parameters are cloned from the first's and
// bound to the drum's baselines though the clip has never been the active one. With Track Link the row then shows
// what the drum's knob does through the first clip.
TEST(InstrumentInputTests, ARowInAnotherClipIsBoundToTheSameDrum) {
	for (bool linked : {false, true}) {
		Instruments world;
		firmware_host::setTrackLink(*world.kit, linked);
		world.learn(*world.drum, 21, params::LOCAL_PAN);
		world.cc(21, 100);
		const int32_t set = world.shownByDrum(params::LOCAL_PAN);

		auto* second = create<InstrumentClip>(world.song);
		second->loopLength = 96;
		CHECK(world.song->sessionClips.insertClipAtIndex(second, world.song->sessionClips.getNumElements())
		      == Error::NONE);
		CHECK(second->setInstrument(world.kit, world.song, nullptr) == Error::NONE);
		NoteRow* row = second->noteRows.insertNoteRowAtIndex(0);
		CHECK(row != nullptr);
		std::array<char, MODEL_STACK_MAX_SIZE> memory{};
		row->setDrum(world.drum, world.kit, world.stack(memory)->addTimelineCounter(second)->addNoteRow(0, row),
		             nullptr, nullptr);
		CHECK(world.kit->isBoundToPresetValues(&second->paramManager));
		CHECK(world.drum->isBoundToPresetValues(&row->paramManager));
		LONGS_EQUAL(set, world.shown(second, world.drum, row->paramManager, params::LOCAL_PAN));

		// The knob turns the active clip's row. The other clip's row follows it only with Track Link.
		world.cc(21, 80);
		const int32_t turned = world.shownByDrum(params::LOCAL_PAN);
		CHECK(turned != set);
		LONGS_EQUAL(linked ? turned : set, world.shown(second, world.drum, row->paramManager, params::LOCAL_PAN));
	}
}

// A synth has two clips. The second is deleted from the song view (Song::removeSessionClip()), and a clip made for
// the synth afterwards takes the parameters it left. Without Track Link those are the deleted clip's own, whatever
// the first clip has done since. With Track Link they follow the shared baseline, which a knob moved meanwhile.
TEST(InstrumentInputTests, AClipMadeForAnInstrumentTakesTheParametersADeletedClipLeft) {
	for (bool linked : {false, true}) {
		Instruments world;
		firmware_host::setTrackLink(*world.synth, linked);
		constexpr int32_t p = params::LOCAL_PAN;
		world.learn(*world.synth, 20, p);
		world.cc(20, 100);
		const int32_t first_set = world.shownBySynth(world.synth_clip, p);

		InstrumentClip* second = world.addSynthClip();
		CHECK(world.synth->isBoundToPresetValues(&second->paramManager));
		LONGS_EQUAL(first_set, world.shownBySynth(second, p));
		world.activate(second);
		world.cc(20, 80);
		const int32_t second_set = world.shownBySynth(second, p);
		CHECK(second_set != first_set);
		world.activate(world.synth_clip);

		const int32_t backups_before = world.backups();
		world.song->removeSessionClip(second, world.song->sessionClips.getIndexForClip(second));
		LONGS_EQUAL(backups_before + 1, world.backups());
		CHECK(world.backupsAreBound());
		world.cc(20, 40);
		const int32_t moved_since = world.shownBySynth(world.synth_clip, p);
		CHECK(moved_since != second_set);

		InstrumentClip* third = world.addSynthClip();
		LONGS_EQUAL(backups_before, world.backups());
		CHECK(world.synth->isBoundToPresetValues(&third->paramManager));
		LONGS_EQUAL(linked ? moved_since : second_set, world.shownBySynth(third, p));
		// And the knob turns it once it's the synth's active clip.
		world.activate(third);
		world.cc(20, 64);
		LONGS_EQUAL(0, world.shownBySynth(third, p));
	}
}

// A new synth replaces a song's synth, as making a new instrument in a clip does
// (InstrumentClipMinder::createNewInstrument(), Song::replaceInstrument()). The clip plays the new synth with the
// new synth's parameters, and the track keeps its learned knob and its Track Link, which the firmware moves to the
// new synth.
TEST(InstrumentInputTests, AnInstrumentIsReplacedInASongWhichGoesOn) {
	for (bool linked : {false, true}) {
		Instruments world;
		firmware_host::setTrackLink(*world.synth, linked);
		constexpr int32_t p = params::LOCAL_PAN;
		world.learn(*world.synth, 20, p);
		world.cc(20, 100);
		CHECK(world.shownBySynth(world.synth_clip, p) != 0);

		ParamManagerForTimeline new_params;
		auto* replacement =
		    static_cast<SoundInstrument*>(StorageManager::createNewInstrument(OutputType::SYNTH, &new_params));
		CHECK(replacement != nullptr);
		replacement->setupAsBlankSynth(&new_params);
		world.song->backUpParamManager(replacement, nullptr, &new_params, true);
		// The new synth's parameters wait in the backups, bound to the new synth's baselines.
		CHECK(world.backupsAreBound());
		world.song->replaceInstrument(world.synth, replacement, false);
		world.synth = replacement;

		CHECK(world.synth_clip->output == replacement);
		CHECK(replacement->getActiveClip() == world.synth_clip);
		CHECK(replacement->isBoundToPresetValues(&world.synth_clip->paramManager));
		CHECK_EQUAL(linked, replacement->isTrackLinked());
		// The new synth's own pan, not the one the old synth's clip had.
		LONGS_EQUAL(0, world.shownBySynth(world.synth_clip, p));
		// The knob learned to the old synth turns the new one's.
		world.cc(20, 90);
		CHECK(world.shownBySynth(world.synth_clip, p) != 0);
		world.cc(20, 64);
		LONGS_EQUAL(0, world.shownBySynth(world.synth_clip, p));
		// The other instruments are as they were.
		world.learn(*world.audio, 24, kPan);
		world.cc(24, 80);
		CHECK(world.ofAudio(params::UNPATCHED_PAN) != 0);
	}
}

namespace {
// The pad of the grid layout that holds a clip: a column per output with a clip, the song's first output rightmost,
// and a row per section, the first at the bottom (SessionView::gridXFromTrack(), SessionView::gridYFromSection()).
// Held past a short press, which selects the clip without entering it, the pad must hold that clip.
std::array<int32_t, 2> gridPadHolding(Clip* clip) {
	int32_t tracks = 0;
	int32_t before = 0;
	for (Output* output = currentSong->firstOutput; output != nullptr; output = output->next) {
		if (output->getActiveClip() == nullptr) {
			continue;
		}
		if (output == clip->output) {
			before = tracks;
		}
		++tracks;
	}
	const std::array<int32_t, 2> at{(tracks - 1) - before - currentSong->songGridScrollX,
	                                (static_cast<int32_t>(kGridHeight) - 1) - clip->section
	                                    + currentSong->songGridScrollY};
	sessionView.padAction(at[0], at[1], 127);
	POINTERS_EQUAL(clip, sessionView.getClipForLayout());
	AudioEngine::audioSampleTimer += kShortPressTime * 2;
	sessionView.padAction(at[0], at[1], 0);
	return at;
}
} // namespace

// In the grid layout, a clip's pad tapped zooms into the clip. Until the zoom ends, the save button pressed must
// leave that clip alone, as in the rows layout, and the gold knobs must still turn something the song has. The press
// used to stay held through the zoom, so the save button deleted the clip being entered, and the gold knobs then
// turned the deleted clip.
TEST(InstrumentInputTests, TheSaveButtonLeavesAClipTheGridIsEntering) {
	Instruments world;
	deluge::gui::setRootUILowLevel(&sessionView);
	struct Leave {
		~Leave() {
			// The gold knobs turn the synth's clip, which goes with the test's song
			view.setActiveModControllableTimelineCounter(currentSong);
			firmware_host::showNoUI();
			currentUIMode = UI_MODE_NONE;
			if (currentSong->sessionLayout == SessionLayoutType::SessionLayoutTypeGrid) {
				currentSong->sessionLayout = SessionLayoutType::SessionLayoutTypeRows;
			}
		}
	} leave;
	Buttons::buttonAction(deluge::hid::button::SESSION_VIEW, true, false);
	sessionView.selectEncoderAction(1);
	Buttons::buttonAction(deluge::hid::button::SESSION_VIEW, false, false);
	CHECK(currentSong->sessionLayout == SessionLayoutType::SessionLayoutTypeGrid);

	const auto at = gridPadHolding(world.synth_clip);
	const int32_t clips = currentSong->sessionClips.getNumElements();

	sessionView.padAction(at[0], at[1], 127);
	sessionView.padAction(at[0], at[1], 0);
	CHECK_EQUAL(UI_MODE_EXPLODE_ANIMATION, currentUIMode);
	Buttons::buttonAction(deluge::hid::button::SAVE, true, false);
	Buttons::buttonAction(deluge::hid::button::SAVE, false, false);

	CHECK_EQUAL(clips, currentSong->sessionClips.getNumElements());
	CHECK(currentSong->sessionClips.getIndexForClip(world.synth_clip) >= 0);
	CHECK(view.activeModControllableModelStack.getTimelineCounterAllowNull() == world.synth_clip
	      || view.activeModControllableModelStack.getTimelineCounterAllowNull() == currentSong);
	sessionView.modEncoderAction(0, -1);
}

namespace {
// A drum's menu, opened with select after AFFECT ENTIRE is turned off, edits the drum. A pad pressed in the clip view
// while AFFECT ENTIRE was on left the sound editor set up for the kit (SoundEditor::potentialShortcutPadAction()), and
// select, in the clip view or the automation editor, then opened the drum's menu on the kit's parameters with no
// sound: entering its master menu froze (E411).
void checkTheDrumsMenuOpenedAfterAffectEntireIsTurnedOff(RootUI& select_in) {
	Instruments world;
	world.song->setCurrentClip(world.kit_clip);
	world.kit->selectedDrum = world.drum;
	world.kit_clip->affectEntire = true;
	int32_t drum_row = 0;
	world.kit_clip->getNoteRowForDrum(world.drum, &drum_row);
	world.kit_clip->yScroll = drum_row; // the drum's row at the bottom
	deluge::gui::setRootUILowLevel(&instrumentClipView);
	view.setActiveModControllableTimelineCounter(world.kit_clip);
	const uint32_t horizontal_menus = runtimeFeatureSettings.get(RuntimeFeatureSettingType::HorizontalMenus);
	runtimeFeatureSettings.set(RuntimeFeatureSettingType::HorizontalMenus, RuntimeFeatureStateToggle::On);
	struct Leave {
		Instruments& world;
		uint32_t horizontal_menus;
		~Leave() {
			for (int32_t i = 0; i < 8 && getCurrentUI() == &soundEditor; ++i) {
				Buttons::buttonAction(deluge::hid::button::BACK, true, false);
				Buttons::buttonAction(deluge::hid::button::BACK, false, false);
			}
			runtimeFeatureSettings.set(RuntimeFeatureSettingType::HorizontalMenus, horizontal_menus);
			view.setActiveModControllableTimelineCounter(nullptr);
			world.song->setCurrentClip(nullptr);
			firmware_host::showNoUI();
		}
	} leave{world, horizontal_menus};
	auto press = [](deluge::hid::Button b) {
		Buttons::buttonAction(b, true, false);
		Buttons::buttonAction(b, false, false);
	};

	// A note's pad tapped with AFFECT ENTIRE on, then AFFECT ENTIRE turned off and the menu opened, in the clip view or
	// after going on to the automation editor.
	instrumentClipView.padAction(3, 0, 127);
	instrumentClipView.padAction(3, 0, 0);
	POINTERS_EQUAL(static_cast<Drum*>(world.drum), world.kit->selectedDrum);
	deluge::gui::setRootUILowLevel(&select_in);
	press(deluge::hid::button::AFFECT_ENTIRE);
	CHECK_FALSE(world.kit_clip->affectEntire);
	press(deluge::hid::button::SELECT_ENC);
	CHECK(getCurrentUI() == &soundEditor);
	POINTERS_EQUAL(world.drum, soundEditor.currentSound);
	POINTERS_EQUAL(world.drum, soundEditor.currentModControllable);
	POINTERS_EQUAL(&world.kit_clip->getNoteRowForDrum(world.drum)->paramManager, soundEditor.currentParamManager);

	// Its master menu, the second item, entered.
	soundEditor.selectEncoderAction(1);
	press(deluge::hid::button::SELECT_ENC);
	CHECK(getCurrentUI() == &soundEditor);
}
} // namespace

TEST(InstrumentInputTests, ADrumsMenuOpenedAfterAffectEntireIsTurnedOffEditsTheDrum) {
	checkTheDrumsMenuOpenedAfterAffectEntireIsTurnedOff(instrumentClipView);
}

TEST(InstrumentInputTests, ADrumsMenuOpenedInTheAutomationEditorAfterAffectEntireIsTurnedOffEditsTheDrum) {
	checkTheDrumsMenuOpenedAfterAffectEntireIsTurnedOff(automationView);
}
// A new row's drum, made with AFFECT ENTIRE on, is the one its menu edits (InstrumentClipView::enterDrumCreator()) -
// even after a pad pressed with AFFECT ENTIRE on, which set the sound editor up for the kit before
// (SoundEditor::potentialShortcutPadAction()).
TEST(InstrumentInputTests, ANewRowsDrumMadeWithAffectEntireOnIsTheOneItsMenuEdits) {
	Instruments world;
	world.song->setCurrentClip(world.kit_clip);
	world.kit->selectedDrum = world.drum;
	world.kit_clip->affectEntire = true;
	int32_t drum_row = 0;
	world.kit_clip->getNoteRowForDrum(world.drum, &drum_row);
	world.kit_clip->yScroll = drum_row; // the drum's row at the bottom
	deluge::gui::setRootUILowLevel(&instrumentClipView);
	view.setActiveModControllableTimelineCounter(world.kit_clip);
	struct Leave {
		Instruments& world;
		~Leave() {
			for (int32_t i = 0; i < 8 && getCurrentUI() == &soundEditor; ++i) {
				Buttons::buttonAction(deluge::hid::button::BACK, true, false);
				Buttons::buttonAction(deluge::hid::button::BACK, false, false);
			}
			view.setActiveModControllableTimelineCounter(nullptr);
			world.song->setCurrentClip(nullptr);
			firmware_host::showNoUI();
		}
	} leave{world};

	// A note's pad tapped with AFFECT ENTIRE on, then a new row given a drum, as auditioning an empty row does.
	instrumentClipView.padAction(3, 0, 127);
	instrumentClipView.padAction(3, 0, 0);
	const int32_t new_row_index = world.kit_clip->noteRows.getNumElements();
	NoteRow* const new_row = world.kit_clip->noteRows.insertNoteRowAtIndex(new_row_index);
	CHECK(new_row != nullptr);
	// The drum creator's first part, which sets the sound editor up before the browser opens. The browser can't open
	// here, as there's no card to browse (unbuilt_card.cpp), and the drum's menu, which would open in its place, leaves
	// the sound editor as it can't open on the file selector either.
	char memory[MODEL_STACK_MAX_SIZE];
	CHECK(instrumentClipView.setUpDrumCreator(
	    currentSong->setupModelStackWithCurrentClip(memory)->addNoteRow(new_row_index, new_row), false));
	CHECK(new_row->drum != nullptr);
	CHECK(new_row->drum->type == DrumType::SOUND);
	auto* const new_drum = static_cast<SoundDrum*>(new_row->drum);
	POINTERS_EQUAL(new_row->drum, world.kit->selectedDrum);
	POINTERS_EQUAL(new_drum, soundEditor.currentSound);
	POINTERS_EQUAL(new_drum, soundEditor.currentModControllable);
	POINTERS_EQUAL(&new_row->paramManager, soundEditor.currentParamManager);
}

// A sample chosen for a drum goes back to the drum's oscillator menu, even with AFFECT ENTIRE on by then - turned on in
// the drum's menu here, or on before a new row's drum was made (InstrumentClipView::enterDrumCreator()). The browser
// closes the sound editor first, so the menu it goes back to is set up again.
TEST(InstrumentInputTests, ADrumsSampleChosenWithAffectEntireOnGoesBackToTheDrumsMenu) {
	Instruments world;
	world.song->setCurrentClip(world.kit_clip);
	world.kit->selectedDrum = world.drum;
	world.kit_clip->affectEntire = false;
	deluge::gui::setRootUILowLevel(&instrumentClipView);
	view.setActiveModControllableTimelineCounter(world.kit_clip);
	const uint32_t horizontal_menus = runtimeFeatureSettings.get(RuntimeFeatureSettingType::HorizontalMenus);
	runtimeFeatureSettings.set(RuntimeFeatureSettingType::HorizontalMenus, RuntimeFeatureStateToggle::On);
	struct Leave {
		Instruments& world;
		uint32_t horizontal_menus;
		~Leave() {
			for (int32_t i = 0; i < 8 && getCurrentUI() == &soundEditor; ++i) {
				Buttons::buttonAction(deluge::hid::button::BACK, true, false);
				Buttons::buttonAction(deluge::hid::button::BACK, false, false);
			}
			sampleBrowser.clearMenuHeadingTo();
			runtimeFeatureSettings.set(RuntimeFeatureSettingType::HorizontalMenus, horizontal_menus);
			view.setActiveModControllableTimelineCounter(nullptr);
			world.song->setCurrentClip(nullptr);
			firmware_host::showNoUI();
		}
	} leave{world, horizontal_menus};
	auto press = [](deluge::hid::Button b) {
		Buttons::buttonAction(b, true, false);
		Buttons::buttonAction(b, false, false);
	};
	auto editsTheDrum = [&] {
		POINTERS_EQUAL(world.drum, soundEditor.currentSound);
		POINTERS_EQUAL(world.drum, soundEditor.currentModControllable);
		POINTERS_EQUAL(&world.kit_clip->getNoteRowForDrum(world.drum)->paramManager, soundEditor.currentParamManager);
	};

	// The drum's menu, then AFFECT ENTIRE turned on in it, then its first oscillator's file selector, which remembers
	// the oscillator's menu to go back to.
	press(deluge::hid::button::SELECT_ENC);
	CHECK(getCurrentUI() == &soundEditor);
	editsTheDrum();
	press(deluge::hid::button::AFFECT_ENTIRE);
	CHECK(world.kit_clip->affectEntire);
	CHECK(soundEditor.setup(world.kit_clip, &deluge::gui::menu_item::file0SelectorMenu, 0));
	editsTheDrum();
	CHECK(sampleBrowser.parentMenuHeadingTo != nullptr);

	// A sample chosen: the browser closes - it can't be opened here, as there's no card to browse (unbuilt_card.cpp) -
	// then the oscillator's menu opens again, on the drum.
	deluge::gui::menu_item::HorizontalMenu* const oscillator_menu = sampleBrowser.parentMenuHeadingTo;
	MenuItem* const file_selector = sampleBrowser.menuItemHeadingTo;
	sampleBrowser.clearMenuHeadingTo();
	SampleBrowser::openMenuHeadingTo(oscillator_menu, file_selector);
	CHECK(getCurrentUI() == &soundEditor);
	POINTERS_EQUAL(oscillator_menu, soundEditor.getCurrentMenuItem());
	editsTheDrum();
}

namespace {
// The song's menu, opened with select from a view with no current clip, as once the clip last entered is deleted. A
// kit's menu is the kit's or its drum's by AFFECT ENTIRE, which the menu asked the current clip about, though it has no
// clip (SoundEditor::shouldEditKitAffectEntire()).
void checkTheSongsMenuOpensWithNoClipEntered(RootUI& select_in) {
	Instruments world;
	world.song->setCurrentClip(nullptr);
	deluge::gui::setRootUILowLevel(&select_in);
	struct Leave {
		~Leave() {
			soundEditor.currentSound = nullptr;
			soundEditor.currentModControllable = nullptr;
			soundEditor.currentParamManager = nullptr;
			firmware_host::showNoUI();
		}
	} leave;
	Buttons::buttonAction(deluge::hid::button::SELECT_ENC, true, false);
	Buttons::buttonAction(deluge::hid::button::SELECT_ENC, false, false);

	CHECK(getCurrentUI() == &soundEditor);
	POINTERS_EQUAL(&world.song->globalEffectable, soundEditor.currentModControllable);
}
} // namespace

TEST(InstrumentInputTests, TheSongsMenuOpensInTheSongViewWithNoClipEntered) {
	checkTheSongsMenuOpensWithNoClipEntered(sessionView);
}

TEST(InstrumentInputTests, TheSongsMenuOpensInTheArrangerWithNoClipEntered) {
	checkTheSongsMenuOpensWithNoClipEntered(arrangerView);
}

// The synth mode menu offers the physical mode once its community feature is on. A sound already in it (loaded from a
// file) shows it with the feature off too, so it can be seen and switched out of
TEST(InstrumentInputTests, ThePhysicalModeIsOfferedOnceItsFeatureIsOnOrTheSoundIsInIt) {
	Instruments world;
	soundEditor.currentSound = world.synth;
	deluge::gui::menu_item::SynthModeSelection menu{l10n::String::STRING_FOR_SYNTH_MODE};
	const uint32_t enabled = runtimeFeatureSettings.get(RuntimeFeatureSettingType::EnablePhysicalEngine);
	const auto offered = [&] { return static_cast<int32_t>(menu.size()); };

	runtimeFeatureSettings.set(RuntimeFeatureSettingType::EnablePhysicalEngine, RuntimeFeatureStateToggle::Off);
	CHECK_EQUAL(kNumSynthModes - 1, offered());
	runtimeFeatureSettings.set(RuntimeFeatureSettingType::EnablePhysicalEngine, RuntimeFeatureStateToggle::On);
	CHECK_EQUAL(kNumSynthModes, offered());

	world.synth->setSynthMode(SynthMode::PHYSICAL, world.song);
	runtimeFeatureSettings.set(RuntimeFeatureSettingType::EnablePhysicalEngine, RuntimeFeatureStateToggle::Off);
	CHECK_EQUAL(kNumSynthModes, offered());
	world.synth->setSynthMode(SynthMode::SUBTRACTIVE, world.song);
	CHECK_EQUAL(kNumSynthModes - 1, offered());

	runtimeFeatureSettings.set(RuntimeFeatureSettingType::EnablePhysicalEngine, enabled);
	soundEditor.currentSound = nullptr;
}
