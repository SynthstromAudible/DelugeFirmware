// MIDI input reaching the firmware's own instruments. Everything from PlaybackHandler::midiCCReceived() and
// pitchBendReceived() to the parameter is the firmware's: the dispatch, each instrument's way of passing the message
// on (SoundInstrument, Kit and its SoundDrums, AudioOutput), the learned-knob handlers and MIDI Follow.
#include "CppUTest/TestHarness.h"
#include "automation_editor.h"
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
#include "hid/buttons.h"
#include "instruments.h"
#include "model/settings/runtime_feature_settings.h"
#include "processing/engines/audio_engine.h"
#include "storage/flash_storage.h"
#include <array>
#include <limits>
#include <string>
#include <vector>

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
		showNoUI();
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
