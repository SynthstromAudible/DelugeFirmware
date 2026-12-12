// The automation view's behaviour as its documentation describes it (website/src/content/docs/features/
// automation_view.mdx): pads, long presses, the gold knobs, pad selection mode, shifting, copying and pasting,
// deleting, the clip's length, choosing the parameter, and the clip view's automation defaults, for a synth's
// parameters and routes, a kit's rows and the kit, a MIDI clip's CCs and the arrangement. Each test checks what the
// view then shows, on the grid, the display and the gold knobs' indicators (misrendered()), as well as the values. The
// integrated tests chain them with the clip view, saving and loading, scrolling and zooming, undo and redo, and
// playback.
#include "CppUTest/TestHarness.h"
#include "automation_editor.h"
#include "firmware_host.h"
#include "gui/ui/ui.h"
#include "gui/ui_timer_manager.h"
#include "gui/views/automation_view.h"
#include "gui/views/instrument_clip_view.h"
#include "gui/views/view.h"
#include "hid/button.h"
#include "hid/buttons.h"
#include "hid/display/oled.h"
#include "hid/led/pad_leds.h"
#include "instruments.h"
#include "memory/memory_allocator_interface.h"
#include "model/clip/clip_instance.h"
#include "model/model_stack.h"
#include "model/note/note.h"
#include "model/note/note_row.h"
#include "playback/playback_handler.h"
#include "processing/engines/audio_engine.h"
#include "song_files.h"
#include "storage/flash_storage.h"
#include <algorithm>
#include <array>
#include <cstdlib>
#include <string>
#include <vector>

namespace {
namespace button = deluge::hid::button;

// The values a pad's row gives a parameter, as knob positions, from the bottom row up, and a route's.
constexpr std::array<int32_t, kDisplayHeight> kRowValues{0, 18, 37, 55, 73, 91, 110, 128};
constexpr std::array<int32_t, kDisplayHeight> kRouteRowValues{-128, -90, -60, -30, 30, 60, 90, 128};
// The shortcut pads, held with shift, which toggle interpolation and pad selection mode.
constexpr int32_t kInterpolationPadY = 6;
constexpr int32_t kPadSelectionPadY = 7;
// The synth's LPF and HPF frequencies' shortcut pads (params::patchedParamShortcuts).
constexpr std::array<int32_t, 2> kLpfPad{8, 7};
constexpr std::array<int32_t, 2> kHpfPad{9, 7};

void press(deluge::hid::Button b) {
	Buttons::buttonAction(b, true, false);
}
void release(deluge::hid::Button b) {
	Buttons::buttonAction(b, false, false);
}
void tap(int32_t x, int32_t y) {
	automationView.padAction(x, y, 127);
	automationView.padAction(x, y, 0);
}
// Held long enough for the gold knobs to turn it, rather than tapped.
void holdOn() {
	AudioEngine::audioSampleTimer += kEditPadHoldTime + 1;
}
// The grid's animations, which the pads' driver runs on its timer: a scroll moves a column a frame, and a zoom ends
// once it's had its time (PadLEDs::horizontal::renderScroll(), PadLEDs::renderZoom()). Nothing else is done until they
// end.
void finishAnimations() {
	while (isUIModeActive(UI_MODE_HORIZONTAL_SCROLL)) {
		PadLEDs::horizontal::renderScroll();
	}
	if (isUIModeActive(UI_MODE_HORIZONTAL_ZOOM)) {
		AudioEngine::audioSampleTimer += kSampleRate;
		PadLEDs::renderZoom();
	}
}
// The horizontal encoder turned, which scrolls a page a detent; held and turned, which zooms, out to the left.
void scroll(int32_t offset) {
	automationView.horizontalEncoderAction(offset);
	finishAnimations();
}
void zoom(int32_t offset) {
	press(button::X_ENC);
	automationView.horizontalEncoderAction(offset);
	finishAnimations();
	release(button::X_ENC);
}
// Back undoes the last edit, and shift and back redo it.
void undo() {
	press(button::BACK);
	release(button::BACK);
	finishAnimations();
}
void redo() {
	press(button::SHIFT);
	press(button::BACK);
	release(button::BACK);
	release(button::SHIFT);
	finishAnimations();
}
// A route from the first global LFO to the synth's pan.
int32_t lfoToPan() {
	ParamDescriptor route;
	route.setToHaveParamAndSource(params::LOCAL_PAN, PatchSource::LFO_GLOBAL_1);
	return static_cast<int32_t>(route.data);
}

// The automation editor on one parameter of a clip, the clip 192 ticks unless said otherwise: the grid's sixteen pads,
// twelve to a pad, a page.
class ParamEditor {
public:
	ParamEditor(Instruments& world, Clip* clip, params::Kind kind, int32_t id, int32_t length = 192)
	    : world_(world), clip_(clip) {
		world.song->setCurrentClip(clip);
		clip->loopLength = length;
		world.song->xZoom[NAVIGATION_CLIP] = 12;
		world.song->xScroll[NAVIGATION_CLIP] = 0;
		automationView.onArrangerView = false;
		automationView.navSysId = NAVIGATION_CLIP;
		start(kind, id);
	}
	// The automation editor on one of the arrangement's parameters, the arrangement 192 ticks long.
	ParamEditor(Instruments& world, params::Kind kind, int32_t id) : world_(world), clip_(world.synth_clip) {
		world.song->setCurrentClip(world.synth_clip);
		const int32_t i = world.synth->clipInstances.insertAtKey(0);
		ClipInstance* instance = world.synth->clipInstances.getElement(i);
		instance->length = 192;
		instance->clip = world.synth_clip;
		world.song->xZoom[NAVIGATION_ARRANGEMENT] = 12;
		world.song->xScroll[NAVIGATION_ARRANGEMENT] = 0;
		automationView.onArrangerView = true;
		automationView.navSysId = NAVIGATION_ARRANGEMENT;
		world.song->lastSelectedParamID = id;
		world.song->lastSelectedParamKind = kind;
		start(kind, id);
	}
	~ParamEditor() {
		// The copied automation outlives the clip it came from, until the next copy.
		if (automationView.copiedParamAutomation.nodes != nullptr) {
			delugeDealloc(automationView.copiedParamAutomation.nodes);
			automationView.copiedParamAutomation = {};
		}
		view.setActiveModControllableTimelineCounter(nullptr);
		automationView.initPadSelection();
		automationView.padSelectionOn = false;
		automationView.interpolation = FlashStorage::automationInterpolate;
		automationView.onArrangerView = false;
		world_.song->setCurrentClip(nullptr);
		showNoUI();
	}
	ParamEditor(const ParamEditor&) = delete;
	ParamEditor& operator=(const ParamEditor&) = delete;
	ParamEditor(ParamEditor&&) = delete;
	ParamEditor& operator=(ParamEditor&&) = delete;

	// The parameter's knob position, 0 to 128 (-128 to 128 for a route), at a position, as its automation plays it.
	[[nodiscard]] int32_t at(int32_t pos) const {
		std::array<char, MODEL_STACK_MAX_SIZE> memory{};
		ModelStackWithAutoParam* param = lane(memory);
		return param->paramCollection->paramValueToKnobPos(param->autoParam->getValuePossiblyAtPos(pos, param), param)
		       + kKnobPosOffset;
	}
	// The knob position of each of the grid's sixteen steps, at its start, on the first page or one from a position.
	[[nodiscard]] std::array<int32_t, kDisplayWidth> steps(int32_t page_start = 0) const {
		std::array<int32_t, kDisplayWidth> values{};
		for (int32_t x = 0; x < kDisplayWidth; ++x) {
			values.at(x) = at(page_start + (x * 12));
		}
		return values;
	}
	// The parameter's knob position as it is now, which the sound plays.
	[[nodiscard]] int32_t now() const {
		std::array<char, MODEL_STACK_MAX_SIZE> memory{};
		ModelStackWithAutoParam* param = lane(memory);
		return param->paramCollection->paramValueToKnobPos(param->autoParam->getCurrentValue(), param) + kKnobPosOffset;
	}
	[[nodiscard]] bool automated() const {
		std::array<char, MODEL_STACK_MAX_SIZE> memory{};
		ModelStackWithAutoParam* param = lane(memory);
		return param->autoParam->isAutomated();
	}
	// Another of the clip's parameters, as the editor would edit it.
	[[nodiscard]] AutoParam* other(params::Kind kind, int32_t id) const {
		std::array<char, MODEL_STACK_MAX_SIZE> memory{};
		ModelStackWithTimelineCounter* stack = currentSong->setupModelStackWithCurrentClip(memory.data());
		return automationView.getModelStackWithParamForClip(stack, clip_, id, kind)->autoParam;
	}

private:
	void start(params::Kind kind, int32_t id) {
		clip_->lastSelectedParamID = id;
		clip_->lastSelectedParamKind = kind;
		automationView.initPadSelection();
		automationView.padSelectionOn = false;
		automationView.interpolation = FlashStorage::automationInterpolate;
		deluge::gui::setRootUILowLevel(&automationView);
		// The clip's knobs, or the song's on the arrangement, are the ones the editor turns, as when it regains focus
		// (AutomationView::focusRegained()).
		if (automationView.onArrangerView) {
			currentSong->affectEntire = true;
			view.setActiveModControllableTimelineCounter(currentSong);
		}
		else {
			view.setActiveModControllableTimelineCounter(clip_);
		}
		// Shown as when chosen (AutomationView::handleParameterSelection()).
		automationView.displayAutomation(true);
	}
	ModelStackWithAutoParam* lane(std::array<char, MODEL_STACK_MAX_SIZE>& memory) const {
		if (automationView.onArrangerView) {
			ModelStackWithThreeMainThings* stack = currentSong->setupModelStackWithSongAsTimelineCounter(memory.data());
			return currentSong->getModelStackWithParam(stack, currentSong->lastSelectedParamID);
		}
		ModelStackWithTimelineCounter* stack = currentSong->setupModelStackWithCurrentClip(memory.data());
		return automationView.getModelStackWithParamForClip(stack, clip_);
	}

	Instruments& world_;
	Clip* clip_;
};
} // namespace

TEST_GROUP(AutomationViewTests){};

// Pads ---------------------------------------------------------------------------------------------------------------

// A parameter without automation shows its value on every step, dimly, and "not automated".
TEST(AutomationViewTests, AParameterWithoutAutomationShowsDimly) {
	Instruments world;
	ParamEditor editor(world, world.synth_clip, params::Kind::PATCHED, params::LOCAL_LPF_FREQ);
	const std::string shown = misrendered({}, {});

	CHECK_FALSE(editor.automated());
	STRCMP_EQUAL("", shown.c_str());
}

// A pad sets its whole step to its row's value, from 0 on the bottom row to 128 on the top, which the display shows
// as the menu does, 0 to 50, and automates the parameter: its steps then show brightly.
TEST(AutomationViewTests, APadSetsItsStepToItsRowsValue) {
	Instruments world;
	ParamEditor editor(world, world.synth_clip, params::Kind::PATCHED, params::LOCAL_LPF_FREQ);
	std::array<std::string, kDisplayHeight> held{};
	for (int32_t y = 0; y < kDisplayHeight; ++y) {
		automationView.padAction(2 * y, y, 127);
		held.at(y) = misrendered({2 * y}, {});
		automationView.padAction(2 * y, y, 0);
	}
	const std::string released = misrendered({}, {});

	CHECK(editor.automated());
	for (int32_t y = 0; y < kDisplayHeight; ++y) {
		LONGS_EQUAL(kRowValues.at(y), editor.at(2 * y * 12));
		LONGS_EQUAL(kRowValues.at(y), editor.at((2 * y * 12) + 11));
		STRCMP_EQUAL("", held.at(y).c_str());
	}
	LONGS_EQUAL(50, view.calculateKnobPosForDisplay(params::Kind::PATCHED, params::LOCAL_LPF_FREQ, 128));
	STRCMP_EQUAL("", released.c_str());
}

// Two pads pressed in one column set its step to the middle of their rows' ranges.
TEST(AutomationViewTests, TwoPadsInAColumnSetItsStepBetweenThem) {
	Instruments world;
	ParamEditor editor(world, world.synth_clip, params::Kind::PATCHED, params::LOCAL_LPF_FREQ);
	automationView.padAction(4, 2, 127);
	automationView.padAction(4, 6, 127);
	const std::string held = misrendered({4}, {});
	automationView.padAction(4, 6, 0);
	automationView.padAction(4, 2, 0);

	// Row 2's range starts at 33, row 6's ends at 112.
	LONGS_EQUAL((33 + 112) / 2, editor.at(48));
	STRCMP_EQUAL("", held.c_str());
	STRCMP_EQUAL("", misrendered({}, {}).c_str());
}

// A route's pads run from -128, -50 on the display, to 128, +50, and its two middle pads together set it to 0.
TEST(AutomationViewTests, ARoutesPadsRunFromMinusFiftyToFifty) {
	Instruments world;
	ParamEditor editor(world, world.synth_clip, params::Kind::PATCH_CABLE, lfoToPan());
	std::array<std::string, kDisplayHeight> held{};
	for (int32_t y = 0; y < kDisplayHeight; ++y) {
		automationView.padAction(y, y, 127);
		held.at(y) = misrendered({y}, {});
		automationView.padAction(y, y, 0);
	}
	automationView.padAction(10, 3, 127);
	automationView.padAction(10, 4, 127);
	const std::string middle_held = misrendered({10}, {});
	automationView.padAction(10, 4, 0);
	automationView.padAction(10, 3, 0);

	for (int32_t y = 0; y < kDisplayHeight; ++y) {
		LONGS_EQUAL(kRouteRowValues.at(y), editor.at(y * 12));
		STRCMP_EQUAL("", held.at(y).c_str());
	}
	LONGS_EQUAL(-50, view.calculateKnobPosForDisplay(params::Kind::PATCH_CABLE, lfoToPan(), -128));
	LONGS_EQUAL(50, view.calculateKnobPosForDisplay(params::Kind::PATCH_CABLE, lfoToPan(), 128));
	LONGS_EQUAL(0, editor.at(120));
	STRCMP_EQUAL("", middle_held.c_str());
	STRCMP_EQUAL("", misrendered({}, {}).c_str());
}

// Long presses ----------------------------------------------------------------------------------------------------

// A pad held and a second pressed ramp the steps from the first's value to the second's. With interpolation on, the
// default, the ramp is smooth through each step.
TEST(AutomationViewTests, ALongPressRampsSmoothlyWithInterpolation) {
	Instruments world;
	ParamEditor editor(world, world.synth_clip, params::Kind::PATCHED, params::LOCAL_LPF_FREQ);
	const bool interpolating = automationView.interpolation;
	automationView.padAction(0, 0, 127);
	automationView.padAction(15, 7, 127);
	const std::string held = misrendered({0, 15}, {});
	automationView.padAction(15, 7, 0);
	automationView.padAction(0, 0, 0);
	const std::array<int32_t, kDisplayWidth> steps = editor.steps();

	CHECK(interpolating);
	LONGS_EQUAL(0, editor.at(0));
	LONGS_EQUAL(128, editor.at(189));
	for (int32_t x = 1; x < kDisplayWidth; ++x) {
		CHECK(steps.at(x) > steps.at(x - 1));
	}
	// Halfway through a step, between its start and the next's.
	CHECK(editor.at(90) > steps.at(7));
	CHECK(editor.at(90) < steps.at(8));
	STRCMP_EQUAL("", held.c_str());
	STRCMP_EQUAL("", misrendered({}, {}).c_str());
}

// Shift and the interpolation pad turn interpolation off: a long press then ramps in steps, each step's value held
// through it. Pressed again, they turn it back on.
TEST(AutomationViewTests, ALongPressStepsWithoutInterpolation) {
	Instruments world;
	ParamEditor editor(world, world.synth_clip, params::Kind::PATCHED, params::LOCAL_LPF_FREQ);
	press(button::SHIFT);
	tap(0, kInterpolationPadY);
	release(button::SHIFT);
	const bool interpolating = automationView.interpolation;
	automationView.padAction(0, 0, 127);
	automationView.padAction(15, 7, 127);
	automationView.padAction(15, 7, 0);
	automationView.padAction(0, 0, 0);
	const std::array<int32_t, kDisplayWidth> steps = editor.steps();
	const int32_t halfway = editor.at(90);
	press(button::SHIFT);
	tap(0, kInterpolationPadY);
	release(button::SHIFT);

	CHECK_FALSE(interpolating);
	CHECK(automationView.interpolation);
	for (int32_t x = 1; x < kDisplayWidth; ++x) {
		CHECK(steps.at(x) > steps.at(x - 1));
	}
	LONGS_EQUAL(steps.at(7), halfway);
	STRCMP_EQUAL("", misrendered({}, {}).c_str());
}

// The gold knobs --------------------------------------------------------------------------------------------------

// A gold knob turned while a pad is held turns that pad's step from its value, and no other.
TEST(AutomationViewTests, AGoldKnobTurnsAHeldPadsStep) {
	Instruments world;
	ParamEditor editor(world, world.synth_clip, params::Kind::PATCHED, params::LOCAL_LPF_FREQ);
	tap(2, 3);
	tap(3, 3);
	tap(4, 3);
	automationView.padAction(3, 3, 127);
	holdOn();
	automationView.modEncoderAction(1, 5);
	const std::string held = misrendered({3}, {});
	automationView.padAction(3, 3, 0);

	LONGS_EQUAL(kRowValues[3], editor.at(24));
	LONGS_EQUAL(kRowValues[3] + 5, editor.at(36));
	LONGS_EQUAL(kRowValues[3], editor.at(48));
	STRCMP_EQUAL("", held.c_str());
	STRCMP_EQUAL("", misrendered({}, {}).c_str());
}

// While a long press's first pad is held, the left gold knob turns its start and the right its end, re-ramping
// between them, the knobs' indicators showing each. Let go, the indicators show the parameter's value again.
TEST(AutomationViewTests, ALongPressesGoldKnobsTurnItsEnds) {
	Instruments world;
	ParamEditor editor(world, world.synth_clip, params::Kind::PATCHED, params::LOCAL_LPF_FREQ);
	automationView.padAction(0, 0, 127);
	automationView.padAction(15, 7, 127);
	automationView.padAction(15, 7, 0);
	holdOn();
	automationView.modEncoderAction(0, 10);
	automationView.modEncoderAction(1, -10);
	const std::string held = misrendered({0, 15}, {});
	const std::array<int32_t, kDisplayWidth> steps = editor.steps();
	automationView.padAction(0, 0, 0);

	LONGS_EQUAL(10, editor.at(0));
	LONGS_EQUAL(118, editor.at(189));
	for (int32_t x = 1; x < kDisplayWidth; ++x) {
		CHECK(steps.at(x) >= steps.at(x - 1));
	}
	STRCMP_EQUAL("", held.c_str());
	STRCMP_EQUAL("", misrendered({}, {}).c_str());
}

// A gold knob turned with no pad held, on a parameter without automation, turns every step together, leaving it
// without automation.
TEST(AutomationViewTests, AGoldKnobTurnsEveryStepOfAParameterWithoutAutomation) {
	Instruments world;
	ParamEditor editor(world, world.synth_clip, params::Kind::PATCHED, params::LOCAL_LPF_FREQ);
	const int32_t before = editor.at(0);
	automationView.modEncoderAction(0, 8);
	const std::array<int32_t, kDisplayWidth> steps = editor.steps();

	CHECK_FALSE(editor.automated());
	for (int32_t step : steps) {
		LONGS_EQUAL(before + 8, step);
	}
	STRCMP_EQUAL("", misrendered({}, {}).c_str());
}

// Pad selection mode ----------------------------------------------------------------------------------------------

// Shift and the pad selection pad enter pad selection mode, the cursor on the first pad, and leave it.
TEST(AutomationViewTests, PadSelectionModesShortcutEntersAndLeavesIt) {
	Instruments world;
	ParamEditor editor(world, world.synth_clip, params::Kind::PATCHED, params::LOCAL_LPF_FREQ);
	tap(5, 6);
	press(button::SHIFT);
	tap(0, kPadSelectionPadY);
	release(button::SHIFT);
	const bool entered = automationView.padSelectionOn;
	const std::string in_mode = misrendered({0}, {0});
	press(button::SHIFT);
	tap(0, kPadSelectionPadY);
	release(button::SHIFT);

	CHECK(entered);
	CHECK_FALSE(automationView.padSelectionOn);
	STRCMP_EQUAL("", in_mode.c_str());
	STRCMP_EQUAL("", misrendered({}, {}).c_str());
}

// In pad selection mode a pad selects its step, the cursor on it, rather than setting it, and the gold knobs turn it.
TEST(AutomationViewTests, APadInPadSelectionModeSelectsItsStep) {
	Instruments world;
	ParamEditor editor(world, world.synth_clip, params::Kind::PATCHED, params::LOCAL_LPF_FREQ);
	const std::array<int32_t, kDisplayWidth> before = editor.steps();
	press(button::SHIFT);
	tap(0, kPadSelectionPadY);
	release(button::SHIFT);
	tap(5, 7);
	const std::array<int32_t, kDisplayWidth> selected = editor.steps();
	const std::string shown = misrendered({5}, {5});
	automationView.modEncoderAction(0, 4);

	CHECK(before == selected);
	LONGS_EQUAL(before[5] + 4, editor.at(60));
	LONGS_EQUAL(before[4], editor.at(48));
	STRCMP_EQUAL("", shown.c_str());
	STRCMP_EQUAL("", misrendered({5}, {5}).c_str());
}

// In pad selection mode a long press selects two pads, a cursor on each, the left knob's indicator showing the left's
// value and the right's the right's. A pad between them held shows its value, leaving them selected, and a pad tapped
// is then selected alone.
TEST(AutomationViewTests, ALongPressInPadSelectionModeSelectsTwoPads) {
	Instruments world;
	ParamEditor editor(world, world.synth_clip, params::Kind::PATCHED, params::LOCAL_LPF_FREQ);
	automationView.padAction(0, 0, 127);
	automationView.padAction(15, 7, 127);
	automationView.padAction(15, 7, 0);
	automationView.padAction(0, 0, 0);
	press(button::SHIFT);
	tap(0, kPadSelectionPadY);
	release(button::SHIFT);
	automationView.padAction(2, 0, 127);
	automationView.padAction(9, 0, 127);
	automationView.padAction(9, 0, 0);
	automationView.padAction(2, 0, 0);
	const std::string two = misrendered({2, 9}, {2, 9});
	automationView.padAction(5, 0, 127);
	AudioEngine::audioSampleTimer += kShortPressTime + 1;
	const std::string querying = misrendered({5}, {2, 9});
	automationView.padAction(5, 0, 0);
	const std::string queried = misrendered({2, 9}, {2, 9});
	const bool still_two = automationView.multiPadPressSelected;
	tap(7, 0);

	CHECK(still_two);
	CHECK_FALSE(automationView.multiPadPressSelected);
	STRCMP_EQUAL("", two.c_str());
	STRCMP_EQUAL("", querying.c_str());
	STRCMP_EQUAL("", queried.c_str());
	STRCMP_EQUAL("", misrendered({7}, {7}).c_str());
}

// Shifting ------------------------------------------------------------------------------------------------------------

// The vertical encoder held and the horizontal turned shift the automation of the parameter shown a step along the
// clip, wrapping round its end, and no other parameter's.
TEST(AutomationViewTests, ShiftingMovesOnlyTheShownParametersAutomation) {
	Instruments world;
	ParamEditor editor(world, world.synth_clip, params::Kind::PATCHED, params::LOCAL_LPF_FREQ);
	for (int32_t x = 0; x < kDisplayWidth; ++x) {
		tap(x, x % kDisplayHeight);
	}
	AutoParam* hpf = editor.other(params::Kind::PATCHED, params::LOCAL_HPF_FREQ);
	CHECK(hpf->setNodeAtPos(0, 0, false) >= 0);
	CHECK(hpf->setNodeAtPos(96, 1 << 30, false) >= 0);
	const int32_t hpf_before = hpf->getValueAtPos(100, nullptr);
	const std::array<int32_t, kDisplayWidth> before = editor.steps();
	press(button::Y_ENC);
	automationView.horizontalEncoderAction(1);
	release(button::Y_ENC);
	const std::array<int32_t, kDisplayWidth> after = editor.steps();

	for (int32_t x = 0; x < kDisplayWidth; ++x) {
		LONGS_EQUAL(before.at((x + kDisplayWidth - 1) % kDisplayWidth), after.at(x));
	}
	LONGS_EQUAL(hpf_before, hpf->getValueAtPos(100, nullptr));
	STRCMP_EQUAL("", misrendered({}, {}).c_str());
}

// In the arrangement's editor, the song's automation shifts a step along the arrangement, wrapping round its end, and
// back. Its value past the end, where a pad pressed on the last step leaves a node, stays put.
TEST(AutomationViewTests, ShiftingTheSongsAutomationWrapsRoundTheArrangement) {
	Instruments world;
	ParamEditor editor(world, params::Kind::UNPATCHED_GLOBAL, params::UNPATCHED_LPF_FREQ);
	for (int32_t x = 0; x < kDisplayWidth; ++x) {
		tap(x, x % kDisplayHeight);
	}
	const int32_t past_end = editor.at(192);
	const std::array<int32_t, kDisplayWidth> before = editor.steps();
	press(button::Y_ENC);
	automationView.horizontalEncoderAction(1);
	release(button::Y_ENC);
	const std::array<int32_t, kDisplayWidth> right = editor.steps();
	const int32_t past_end_right = editor.at(192);
	const std::string right_shown = misrendered({}, {});
	press(button::Y_ENC);
	automationView.horizontalEncoderAction(-1);
	release(button::Y_ENC);

	for (int32_t x = 0; x < kDisplayWidth; ++x) {
		LONGS_EQUAL(before.at((x + kDisplayWidth - 1) % kDisplayWidth), right.at(x));
	}
	LONGS_EQUAL(past_end, past_end_right);
	STRCMP_EQUAL("", right_shown.c_str());
	CHECK(editor.steps() == before);
	LONGS_EQUAL(past_end, editor.at(192));
	STRCMP_EQUAL("", misrendered({}, {}).c_str());
}

// Copying and pasting ---------------------------------------------------------------------------------------------

// Learn and a gold knob's press copy the shown parameter's automation; shift added, they paste it onto the parameter
// then shown, chosen with shift and its shortcut pad. The overview then shows both automated.
TEST(AutomationViewTests, LearnAndAGoldKnobsPressCopyAndPasteAutomation) {
	Instruments world;
	ParamEditor editor(world, world.synth_clip, params::Kind::PATCHED, params::LOCAL_LPF_FREQ);
	for (int32_t x = 0; x < kDisplayWidth; ++x) {
		tap(x, (x * 3) % kDisplayHeight);
	}
	const std::array<int32_t, kDisplayWidth> lpf = editor.steps();
	press(button::LEARN);
	automationView.modEncoderButtonAction(0, true);
	automationView.modEncoderButtonAction(0, false);
	release(button::LEARN);
	press(button::SHIFT);
	tap(kHpfPad[0], kHpfPad[1]);
	const int32_t selected = world.synth_clip->lastSelectedParamID;
	press(button::LEARN);
	automationView.modEncoderButtonAction(1, true);
	automationView.modEncoderButtonAction(1, false);
	release(button::LEARN);
	release(button::SHIFT);
	const std::array<int32_t, kDisplayWidth> hpf = editor.steps();
	const std::string pasted = misrendered({}, {});
	press(button::AFFECT_ENTIRE);
	release(button::AFFECT_ENTIRE);
	const bool overview = automationView.onAutomationOverview();

	LONGS_EQUAL(params::LOCAL_HPF_FREQ, selected);
	CHECK(lpf == hpf);
	STRCMP_EQUAL("", pasted.c_str());
	CHECK(overview);
	STRCMP_EQUAL("", overviewMisrendered({kLpfPad, kHpfPad}).c_str());
}

// Learn and the horizontal encoder's press copy and paste too, as for notes.
TEST(AutomationViewTests, LearnAndTheHorizontalEncodersPressCopyAndPasteAutomation) {
	Instruments world;
	ParamEditor editor(world, world.synth_clip, params::Kind::PATCHED, params::LOCAL_LPF_FREQ);
	for (int32_t x = 0; x < kDisplayWidth; ++x) {
		tap(x, (x * 5) % kDisplayHeight);
	}
	const std::array<int32_t, kDisplayWidth> lpf = editor.steps();
	press(button::LEARN);
	press(button::X_ENC);
	release(button::X_ENC);
	release(button::LEARN);
	press(button::SHIFT);
	tap(kHpfPad[0], kHpfPad[1]);
	press(button::LEARN);
	press(button::X_ENC);
	release(button::X_ENC);
	release(button::LEARN);
	release(button::SHIFT);

	CHECK(lpf == editor.steps());
	STRCMP_EQUAL("", misrendered({}, {}).c_str());
}

// Deleting ------------------------------------------------------------------------------------------------------------

// Shift and a gold knob's press delete the shown parameter's automation, leaving it at the last pad's value.
TEST(AutomationViewTests, ShiftAndAGoldKnobsPressDeleteAutomation) {
	Instruments world;
	ParamEditor editor(world, world.synth_clip, params::Kind::PATCHED, params::LOCAL_LPF_FREQ);
	tap(1, 2);
	tap(6, 5);
	const bool was_automated = editor.automated();
	press(button::SHIFT);
	automationView.modEncoderButtonAction(0, true);
	automationView.modEncoderButtonAction(0, false);
	release(button::SHIFT);

	CHECK(was_automated);
	CHECK_FALSE(editor.automated());
	LONGS_EQUAL(kRowValues[5], editor.at(0));
	STRCMP_EQUAL("", misrendered({}, {}).c_str());
}

// The horizontal encoder held and back pressed delete the shown parameter's automation too.
TEST(AutomationViewTests, TheHorizontalEncoderAndBackDeleteAutomation) {
	Instruments world;
	ParamEditor editor(world, world.synth_clip, params::Kind::PATCHED, params::LOCAL_LPF_FREQ);
	tap(1, 2);
	tap(6, 5);
	press(button::X_ENC);
	press(button::BACK);
	release(button::BACK);
	release(button::X_ENC);

	CHECK_FALSE(editor.automated());
	LONGS_EQUAL(kRowValues[5], editor.at(0));
	STRCMP_EQUAL("", misrendered({}, {}).c_str());
}

// The clip's length -----------------------------------------------------------------------------------------------

// Shift and the horizontal encoder shorten and lengthen the clip, a step at a time, the grid greying the steps past
// its end.
TEST(AutomationViewTests, ShiftAndTheHorizontalEncoderChangeTheClipsLength) {
	Instruments world;
	ParamEditor editor(world, world.synth_clip, params::Kind::PATCHED, params::LOCAL_LPF_FREQ);
	tap(3, 6);
	press(button::SHIFT);
	automationView.horizontalEncoderAction(-1);
	release(button::SHIFT);
	const int32_t shortened = world.synth_clip->loopLength;
	const std::string short_shown = misrendered({}, {});
	press(button::SHIFT);
	automationView.horizontalEncoderAction(1);
	release(button::SHIFT);

	LONGS_EQUAL(180, shortened);
	LONGS_EQUAL(192, world.synth_clip->loopLength);
	STRCMP_EQUAL("", short_shown.c_str());
	STRCMP_EQUAL("", misrendered({}, {}).c_str());
}

// Shift and the horizontal encoder's press double the clip, its automation repeated.
TEST(AutomationViewTests, ShiftAndTheHorizontalEncodersPressDoubleTheClip) {
	Instruments world;
	ParamEditor editor(world, world.synth_clip, params::Kind::PATCHED, params::LOCAL_LPF_FREQ);
	for (int32_t x = 0; x < kDisplayWidth; ++x) {
		tap(x, (x * 3) % kDisplayHeight);
	}
	const std::array<int32_t, kDisplayWidth> before = editor.steps();
	firmware_host::consoleTextShown().clear();
	press(button::SHIFT);
	press(button::X_ENC);
	release(button::X_ENC);
	release(button::SHIFT);
	// The grid zooms out to the doubled clip.
	finishAnimations();

	STRCMP_EQUAL("Clip multiplied", firmware_host::consoleTextShown().c_str());
	LONGS_EQUAL(384, world.synth_clip->loopLength);
	for (int32_t x = 0; x < kDisplayWidth; ++x) {
		LONGS_EQUAL(before.at(x), editor.at(x * 12));
		LONGS_EQUAL(before.at(x), editor.at(192 + (x * 12)));
	}
	STRCMP_EQUAL("", misrendered({}, {}).c_str());
}

// Choosing the parameter --------------------------------------------------------------------------------------------

// Turning select chooses another parameter, which the editor then shows; shift and a parameter's shortcut pad choose
// that one; Affect Entire goes back to the overview.
TEST(AutomationViewTests, SelectAndShortcutPadsChooseTheParameter) {
	Instruments world;
	ParamEditor editor(world, world.synth_clip, params::Kind::PATCHED, params::LOCAL_LPF_FREQ);
	tap(2, 7);
	automationView.selectEncoderAction(1);
	const int32_t turned_to = world.synth_clip->lastSelectedParamID;
	const std::string turned = misrendered({}, {});
	press(button::SHIFT);
	tap(kLpfPad[0], kLpfPad[1]);
	release(button::SHIFT);
	const int32_t chosen = world.synth_clip->lastSelectedParamID;
	const std::string chosen_shown = misrendered({}, {});
	press(button::AFFECT_ENTIRE);
	release(button::AFFECT_ENTIRE);

	CHECK(turned_to != params::LOCAL_LPF_FREQ);
	STRCMP_EQUAL("", turned.c_str());
	LONGS_EQUAL(params::LOCAL_LPF_FREQ, chosen);
	STRCMP_EQUAL("", chosen_shown.c_str());
	CHECK(automationView.onAutomationOverview());
	STRCMP_EQUAL("", overviewMisrendered({kLpfPad}).c_str());
}

// On the overview, a parameter's pad opens it in the editor.
TEST(AutomationViewTests, AnOverviewPadOpensItsParameter) {
	Instruments world;
	ParamEditor editor(world, world.synth_clip, params::Kind::PATCHED, params::LOCAL_LPF_FREQ);
	press(button::AFFECT_ENTIRE);
	release(button::AFFECT_ENTIRE);
	const bool overview = automationView.onAutomationOverview();
	tap(kHpfPad[0], kHpfPad[1]);

	CHECK(overview);
	CHECK(automationView.inAutomationEditor());
	LONGS_EQUAL(params::LOCAL_HPF_FREQ, world.synth_clip->lastSelectedParamID);
	STRCMP_EQUAL("", misrendered({}, {}).c_str());
}

// Routes, kits, MIDI and the arrangement ---------------------------------------------------------------------------

// A route's gold knob turn on a held pad shows -50 to 50, its indicators from the middle.
TEST(AutomationViewTests, AGoldKnobTurnsAHeldRoutesStep) {
	Instruments world;
	ParamEditor editor(world, world.synth_clip, params::Kind::PATCH_CABLE, lfoToPan());
	tap(3, 1);
	automationView.padAction(3, 1, 127);
	holdOn();
	automationView.modEncoderAction(0, -7);
	const std::string held = misrendered({3}, {});
	automationView.padAction(3, 1, 0);

	LONGS_EQUAL(kRouteRowValues[1] - 7, editor.at(36));
	STRCMP_EQUAL("", held.c_str());
	STRCMP_EQUAL("", misrendered({}, {}).c_str());
}

// With Affect Entire off, a kit's editor edits its selected row's sound; with it on, the kit's own parameters.
TEST(AutomationViewTests, AKitsEditorEditsItsRowOrTheKit) {
	Instruments world;
	world.kit->selectedDrum = world.drum;
	world.kit_clip->affectEntire = false;
	std::array<int32_t, 2> row_values{};
	std::array<std::string, 2> row_shown{};
	{
		ParamEditor editor(world, world.kit_clip, params::Kind::PATCHED, params::LOCAL_LPF_FREQ);
		automationView.padAction(4, 6, 127);
		row_shown[0] = misrendered({4}, {});
		automationView.padAction(4, 6, 0);
		row_shown[1] = misrendered({}, {});
		row_values = {editor.at(48), editor.at(0)};
	}
	world.kit_clip->affectEntire = true;
	std::array<int32_t, 2> kit_values{};
	std::array<std::string, 2> kit_shown{};
	bool row_untouched = false;
	{
		ParamEditor editor(world, world.kit_clip, params::Kind::UNPATCHED_GLOBAL, params::UNPATCHED_LPF_FREQ);
		automationView.padAction(7, 2, 127);
		kit_shown[0] = misrendered({7}, {});
		automationView.padAction(7, 2, 0);
		kit_shown[1] = misrendered({}, {});
		kit_values = {editor.at(84), editor.at(48)};
		world.kit_clip->affectEntire = false;
		ParamEditor row(world, world.kit_clip, params::Kind::PATCHED, params::LOCAL_LPF_FREQ);
		row_untouched = row.at(84) == row_values[1];
	}
	world.kit_clip->affectEntire = false;

	LONGS_EQUAL(kRowValues[6], row_values[0]);
	STRCMP_EQUAL("", row_shown[0].c_str());
	STRCMP_EQUAL("", row_shown[1].c_str());
	LONGS_EQUAL(kRowValues[2], kit_values[0]);
	CHECK(kit_values[1] != kRowValues[2]);
	CHECK(row_untouched);
	STRCMP_EQUAL("", kit_shown[0].c_str());
	STRCMP_EQUAL("", kit_shown[1].c_str());
}

// A MIDI clip's CC runs from 0 to 127, which its display shows as is.
TEST(AutomationViewTests, AMidiClipsCCRunsToOneHundredAndTwentySeven) {
	Instruments world;
	InstrumentClip* midi = world.addMidiClip();
	ParamEditor editor(world, midi, params::Kind::MIDI, 74);
	automationView.padAction(5, 7, 127);
	const std::string top = misrendered({5}, {});
	automationView.padAction(5, 7, 0);
	automationView.padAction(6, 3, 127);
	const std::string middle = misrendered({6}, {});
	automationView.padAction(6, 3, 0);

	LONGS_EQUAL(127, editor.at(60));
	LONGS_EQUAL(kRowValues[3], editor.at(72));
	STRCMP_EQUAL("", top.c_str());
	STRCMP_EQUAL("", middle.c_str());
	STRCMP_EQUAL("", misrendered({}, {}).c_str());
}

// The arrangement's editor edits the song's parameters over the arrangement, the grid greying past its end.
TEST(AutomationViewTests, TheArrangementsEditorEditsTheSongsParameters) {
	Instruments world;
	ParamEditor editor(world, params::Kind::UNPATCHED_GLOBAL, params::UNPATCHED_LPF_FREQ);
	world.song->xZoom[NAVIGATION_ARRANGEMENT] = 24;
	automationView.padAction(2, 5, 127);
	const std::string held = misrendered({2}, {});
	automationView.padAction(2, 5, 0);
	automationView.padAction(0, 0, 127);
	automationView.padAction(7, 7, 127);
	const std::string long_press = misrendered({0, 7}, {});
	automationView.padAction(7, 7, 0);
	automationView.padAction(0, 0, 0);

	CHECK(editor.automated());
	LONGS_EQUAL(0, editor.at(0));
	LONGS_EQUAL(128, editor.at(189));
	STRCMP_EQUAL("", held.c_str());
	STRCMP_EQUAL("", long_press.c_str());
	STRCMP_EQUAL("", misrendered({}, {}).c_str());
}

// The clip view's automation defaults --------------------------------------------------------------------------------

namespace {
// The synth's clip in the clip view, a note on its first step, and its LPF frequency automated, as the automation
// editor's pads leave it.
class ClipViewWithAutomation {
public:
	explicit ClipViewWithAutomation(Instruments& world) : world_(world) {
		{
			ParamEditor editor(world, world.synth_clip, params::Kind::PATCHED, params::LOCAL_LPF_FREQ);
			for (int32_t x = 0; x < kDisplayWidth; ++x) {
				tap(x, x % kDisplayHeight);
			}
			lpf_ = editor.steps();
		}
		world.song->setCurrentClip(world.synth_clip);
		deluge::gui::setRootUILowLevel(&instrumentClipView);
		view.setActiveModControllableTimelineCounter(world.synth_clip);
		instrumentClipView.padAction(0, 3, 127);
		instrumentClipView.padAction(0, 3, 0);
	}
	~ClipViewWithAutomation() {
		view.setActiveModControllableTimelineCounter(nullptr);
		world_.song->setCurrentClip(nullptr);
		showNoUI();
	}
	ClipViewWithAutomation(const ClipViewWithAutomation&) = delete;
	ClipViewWithAutomation& operator=(const ClipViewWithAutomation&) = delete;
	ClipViewWithAutomation(ClipViewWithAutomation&&) = delete;
	ClipViewWithAutomation& operator=(ClipViewWithAutomation&&) = delete;

	// The positions of the clip's notes.
	[[nodiscard]] std::vector<int32_t> notes() const {
		std::vector<int32_t> positions;
		for (int32_t r = 0; r < world_.synth_clip->noteRows.getNumElements(); ++r) {
			NoteRow* row = world_.synth_clip->noteRows.getElement(r);
			for (int32_t n = 0; n < row->notes.getNumElements(); ++n) {
				positions.push_back(row->notes.getElement(n)->pos);
			}
		}
		return positions;
	}
	// LPF frequency at each step, as the automation editor set it.
	[[nodiscard]] const std::array<int32_t, kDisplayWidth>& lpf() const { return lpf_; }
	[[nodiscard]] std::array<int32_t, kDisplayWidth> lpfNow() const {
		std::array<char, MODEL_STACK_MAX_SIZE> memory{};
		ModelStackWithTimelineCounter* stack = currentSong->setupModelStackWithCurrentClip(memory.data());
		ModelStackWithAutoParam* param = automationView.getModelStackWithParamForClip(
		    stack, world_.synth_clip, params::LOCAL_LPF_FREQ, params::Kind::PATCHED);
		std::array<int32_t, kDisplayWidth> values{};
		for (int32_t x = 0; x < kDisplayWidth; ++x) {
			values.at(x) =
			    param->paramCollection->paramValueToKnobPos(param->autoParam->getValueAtPos(x * 12, param), param)
			    + kKnobPosOffset;
		}
		return values;
	}

private:
	Instruments& world_;
	std::array<int32_t, kDisplayWidth> lpf_{};
};
} // namespace

// In the clip view, the vertical encoder held and the horizontal turned shift the notes, and by default not the
// automation, which the automation view shifts.
TEST(AutomationViewTests, ShiftingInTheClipViewLeavesAutomation) {
	Instruments world;
	ClipViewWithAutomation clip_view(world);
	const std::vector<int32_t> before = clip_view.notes();
	press(button::Y_ENC);
	instrumentClipView.horizontalEncoderAction(1);
	release(button::Y_ENC);

	CHECK(before == std::vector<int32_t>{0});
	CHECK(clip_view.notes() != before);
	CHECK(clip_view.lpf() == clip_view.lpfNow());
}

// In the clip view, the horizontal encoder held and back pressed clear the notes, and by default not the automation.
TEST(AutomationViewTests, ClearingInTheClipViewLeavesAutomation) {
	Instruments world;
	ClipViewWithAutomation clip_view(world);
	const std::vector<int32_t> before = clip_view.notes();
	press(button::X_ENC);
	press(button::BACK);
	release(button::BACK);
	release(button::X_ENC);

	CHECK(before == std::vector<int32_t>{0});
	CHECK(clip_view.notes().empty());
	CHECK(clip_view.lpf() == clip_view.lpfNow());
}

// In the clip view, a note held and the horizontal encoder pressed and turned nudge the note, and by default not the
// automation.
TEST(AutomationViewTests, NudgingANoteLeavesAutomation) {
	Instruments world;
	ClipViewWithAutomation clip_view(world);
	instrumentClipView.padAction(5, 3, 127);
	instrumentClipView.padAction(5, 3, 0);
	const std::vector<int32_t> before = clip_view.notes();
	instrumentClipView.padAction(5, 3, 127);
	press(button::X_ENC);
	instrumentClipView.horizontalEncoderAction(1);
	release(button::X_ENC);
	instrumentClipView.padAction(5, 3, 0);

	CHECK(before == (std::vector<int32_t>{0, 60}));
	CHECK(clip_view.notes() != before);
	CHECK(clip_view.lpf() == clip_view.lpfNow());
}

// Integrated ---------------------------------------------------------------------------------------------------------

namespace {
// The knob position of each of the grid's sixteen steps of a clip's parameter, at its start, as the editor would read
// it.
std::array<int32_t, kDisplayWidth> stepsOf(Clip* clip, params::Kind kind, int32_t id) {
	std::array<char, MODEL_STACK_MAX_SIZE> memory{};
	ModelStackWithTimelineCounter* stack = currentSong->setupModelStackWithCurrentClip(memory.data());
	ModelStackWithAutoParam* param = automationView.getModelStackWithParamForClip(stack, clip, id, kind);
	std::array<int32_t, kDisplayWidth> values{};
	for (int32_t x = 0; x < kDisplayWidth; ++x) {
		values.at(x) =
		    param->paramCollection->paramValueToKnobPos(param->autoParam->getValuePossiblyAtPos(x * 12, param), param)
		    + kKnobPosOffset;
	}
	return values;
}
// The display as the firmware's main loop draws it once a view has opened (deluge::gui::doAnyPendingOLEDRendering()),
// which for the automation editor shows the parameter's value (View::drawOutputNameFromDetails()).
void drawDisplay() {
	automationView.renderOLED(deluge::hid::display::OLED::main);
}
} // namespace

// The clip button goes from the clip view to the automation view, on its overview, where a parameter's pad opens it;
// automation drawn there is still there, and shown, after the clip button goes back to the clip view and returns to
// the editor, and after the song is saved and loaded, which reopens the editor on the parameter.
TEST(AutomationViewTests, AutomationDrawnInTheViewSurvivesTheClipViewAndASave) {
	Instruments world;
	InstrumentClip* clip = world.synth_clip;
	clip->loopLength = 192;
	world.song->xZoom[NAVIGATION_CLIP] = 12;
	world.song->xScroll[NAVIGATION_CLIP] = 0;
	world.song->setCurrentClip(clip);
	automationView.onArrangerView = false;
	deluge::gui::changeRootUI(&instrumentClipView);
	press(button::CLIP_VIEW);
	release(button::CLIP_VIEW);
	const bool opened_overview = deluge::gui::getRootUI() == &automationView && automationView.onAutomationOverview();
	tap(kLpfPad[0], kLpfPad[1]);
	automationView.padAction(0, 1, 127);
	automationView.padAction(15, 6, 127);
	automationView.padAction(15, 6, 0);
	automationView.padAction(0, 1, 0);
	tap(4, 7);
	const std::array<int32_t, kDisplayWidth> drawn = stepsOf(clip, params::Kind::PATCHED, params::LOCAL_LPF_FREQ);
	const std::string drawn_shown = misrendered({}, {});

	press(button::CLIP_VIEW);
	release(button::CLIP_VIEW);
	const bool in_clip_view = deluge::gui::getRootUI() == &instrumentClipView;
	press(button::CLIP_VIEW);
	release(button::CLIP_VIEW);
	drawDisplay();
	const bool back_in_editor = deluge::gui::getRootUI() == &automationView && automationView.inAutomationEditor()
	                            && clip->lastSelectedParamID == params::LOCAL_LPF_FREQ;
	const std::array<int32_t, kDisplayWidth> returned = stepsOf(clip, params::Kind::PATCHED, params::LOCAL_LPF_FREQ);
	const std::string returned_shown = misrendered({}, {});

	// Saved and loaded, the loaded song replacing this one and its UI shown, as loading a song does
	// (PlaybackHandler::doSongSwap(), setUIForLoadedSong(), which the tests can't run).
	std::string text = save(*world.song);
	view.setActiveModControllableTimelineCounter(nullptr);
	Song* loaded = load(text);
	currentSong = loaded;
	Clip* loaded_clip = loaded->getCurrentClip();
	deluge::gui::setRootUILowLevel(&automationView);
	automationView.opened();
	drawDisplay();
	const bool reopened = loaded_clip != nullptr && automationView.inAutomationEditor()
	                      && loaded_clip->lastSelectedParamID == params::LOCAL_LPF_FREQ
	                      && loaded_clip->lastSelectedParamKind == params::Kind::PATCHED;
	const std::array<int32_t, kDisplayWidth> reloaded =
	    reopened ? stepsOf(loaded_clip, params::Kind::PATCHED, params::LOCAL_LPF_FREQ) : drawn;
	const std::string reloaded_shown = reopened ? misrendered({}, {}) : "";

	view.setActiveModControllableTimelineCounter(nullptr);
	automationView.initPadSelection();
	automationView.interpolation = FlashStorage::automationInterpolate;
	actionLogger.deleteAllLogs();
	loaded->setCurrentClip(nullptr);
	currentSong = world.song;
	loaded->~Song();
	delugeDealloc(loaded);
	world.song->setCurrentClip(nullptr);
	showNoUI();

	CHECK(opened_overview);
	CHECK(drawn.at(0) < drawn.at(15));
	LONGS_EQUAL(128, drawn.at(4));
	STRCMP_EQUAL("", drawn_shown.c_str());
	CHECK(in_clip_view);
	CHECK(back_in_editor);
	CHECK(drawn == returned);
	STRCMP_EQUAL("", returned_shown.c_str());
	CHECK(reopened);
	CHECK(drawn == reloaded);
	STRCMP_EQUAL("", reloaded_shown.c_str());
}

// A clip two pages long: each page's steps are drawn and shown apart, the horizontal encoder scrolling a page a detent
// and no further than the clip's last page.
TEST(AutomationViewTests, ATwoPageClipsPagesAreDrawnAndShownApart) {
	Instruments world;
	ParamEditor editor(world, world.synth_clip, params::Kind::PATCHED, params::LOCAL_LPF_FREQ, 384);
	for (int32_t x = 0; x < kDisplayWidth; ++x) {
		tap(x, x % kDisplayHeight);
	}
	const std::array<int32_t, kDisplayWidth> first_page = editor.steps();
	scroll(1);
	const int32_t scrolled = world.song->xScroll[NAVIGATION_CLIP];
	const std::string second_shown = misrendered({}, {});
	for (int32_t x = 0; x < kDisplayWidth; ++x) {
		tap(x, kDisplayHeight - 1 - (x % kDisplayHeight));
	}
	const std::array<int32_t, kDisplayWidth> second_page = editor.steps(192);
	const std::string second_drawn = misrendered({}, {});
	scroll(1);
	const int32_t past_end = world.song->xScroll[NAVIGATION_CLIP];
	scroll(-1);

	LONGS_EQUAL(192, scrolled);
	LONGS_EQUAL(192, past_end);
	LONGS_EQUAL(0, world.song->xScroll[NAVIGATION_CLIP]);
	for (int32_t x = 0; x < kDisplayWidth; ++x) {
		LONGS_EQUAL(kRowValues.at(x % kDisplayHeight), first_page.at(x));
		LONGS_EQUAL(kRowValues.at(kDisplayHeight - 1 - (x % kDisplayHeight)), second_page.at(x));
	}
	CHECK(first_page == editor.steps());
	STRCMP_EQUAL("", second_shown.c_str());
	STRCMP_EQUAL("", second_drawn.c_str());
	STRCMP_EQUAL("", misrendered({}, {}).c_str());
}

// The horizontal encoder held and turned zooms: out, both pages show on one, a pad to each two steps; back in, one page
// again.
TEST(AutomationViewTests, ZoomingOutShowsBothPagesOnOne) {
	Instruments world;
	ParamEditor editor(world, world.synth_clip, params::Kind::PATCHED, params::LOCAL_LPF_FREQ, 384);
	for (int32_t x = 0; x < kDisplayWidth; ++x) {
		tap(x, 2);
	}
	scroll(1);
	for (int32_t x = 0; x < kDisplayWidth; ++x) {
		tap(x, 6);
	}
	scroll(-1);
	zoom(-1);
	const auto zoomed_out = static_cast<int32_t>(world.song->xZoom[NAVIGATION_CLIP]);
	const std::string out_shown = misrendered({}, {});
	zoom(1);

	LONGS_EQUAL(24, zoomed_out);
	STRCMP_EQUAL("", out_shown.c_str());
	LONGS_EQUAL(12, world.song->xZoom[NAVIGATION_CLIP]);
	LONGS_EQUAL(0, world.song->xScroll[NAVIGATION_CLIP]);
	STRCMP_EQUAL("", misrendered({}, {}).c_str());
}

// Pad selection mode's cursor stays on its column through a scroll, and the gold knobs then turn that column's step on
// the page scrolled to.
TEST(AutomationViewTests, PadSelectionsCursorStaysOnItsColumnThroughAScroll) {
	Instruments world;
	ParamEditor editor(world, world.synth_clip, params::Kind::PATCHED, params::LOCAL_LPF_FREQ, 384);
	press(button::SHIFT);
	tap(0, kPadSelectionPadY);
	release(button::SHIFT);
	tap(5, 0);
	const int32_t first_page_step = editor.at(60);
	scroll(1);
	const int32_t second_page_step = editor.at(192 + 60);
	automationView.modEncoderAction(0, 6);

	LONGS_EQUAL(5, automationView.leftPadSelectedX);
	LONGS_EQUAL(first_page_step, editor.at(60));
	LONGS_EQUAL(second_page_step + 6, editor.at(192 + 60));
	STRCMP_EQUAL("", misrendered({5}, {5}).c_str());
}

// Learn and a gold knob's press copy the page shown, and pasted on another page, it's drawn there.
TEST(AutomationViewTests, APageCopiedPastesOntoAnother) {
	Instruments world;
	ParamEditor editor(world, world.synth_clip, params::Kind::PATCHED, params::LOCAL_LPF_FREQ, 384);
	for (int32_t x = 0; x < kDisplayWidth; ++x) {
		tap(x, (x * 3) % kDisplayHeight);
	}
	const std::array<int32_t, kDisplayWidth> first_page = editor.steps();
	press(button::LEARN);
	automationView.modEncoderButtonAction(0, true);
	automationView.modEncoderButtonAction(0, false);
	release(button::LEARN);
	scroll(1);
	press(button::SHIFT);
	press(button::LEARN);
	automationView.modEncoderButtonAction(0, true);
	automationView.modEncoderButtonAction(0, false);
	release(button::LEARN);
	release(button::SHIFT);

	CHECK(first_page == editor.steps(192));
	CHECK(first_page == editor.steps());
	STRCMP_EQUAL("", misrendered({}, {}).c_str());
}

// Back undoes each of the editor's edits in turn, a pad, a long press, a pad's gold knob turn and a deletion, each
// shown as it was; shift and back redo them.
TEST(AutomationViewTests, EachEditIsUndoneAndRedone) {
	Instruments world;
	ParamEditor editor(world, world.synth_clip, params::Kind::PATCHED, params::LOCAL_LPF_FREQ);
	std::array<std::array<int32_t, kDisplayWidth>, 5> states{};
	std::array<bool, 5> automated{};
	auto record = [&](size_t i) {
		states.at(i) = editor.steps();
		automated.at(i) = editor.automated();
	};
	record(0);
	tap(3, 5);
	record(1);
	automationView.padAction(0, 0, 127);
	automationView.padAction(15, 7, 127);
	automationView.padAction(15, 7, 0);
	automationView.padAction(0, 0, 0);
	record(2);
	automationView.padAction(6, 2, 127);
	holdOn();
	automationView.modEncoderAction(0, 9);
	automationView.padAction(6, 2, 0);
	record(3);
	press(button::SHIFT);
	automationView.modEncoderButtonAction(0, true);
	automationView.modEncoderButtonAction(0, false);
	release(button::SHIFT);
	record(4);

	std::array<std::string, 4> undone_shown{};
	std::array<bool, 4> undone_right{};
	for (int32_t i = 3; i >= 0; --i) {
		firmware_host::consoleTextShown().clear();
		undo();
		undone_right.at(i) = editor.steps() == states.at(i) && editor.automated() == automated.at(i)
		                     && firmware_host::consoleTextShown() == "Undo";
		undone_shown.at(i) = misrendered({}, {});
	}
	std::array<std::string, 4> redone_shown{};
	std::array<bool, 4> redone_right{};
	for (size_t i = 1; i <= 4; ++i) {
		firmware_host::consoleTextShown().clear();
		redo();
		redone_right.at(i - 1) = editor.steps() == states.at(i) && editor.automated() == automated.at(i)
		                         && firmware_host::consoleTextShown() == "Redo";
		redone_shown.at(i - 1) = misrendered({}, {});
	}

	CHECK_FALSE(automated[0]);
	CHECK(automated[3]);
	CHECK_FALSE(automated[4]);
	for (size_t i = 0; i < 4; ++i) {
		CHECK(undone_right.at(i));
		STRCMP_EQUAL("", undone_shown.at(i).c_str());
		CHECK(redone_right.at(i));
		STRCMP_EQUAL("", redone_shown.at(i).c_str());
	}
}

// Back undoes a change of the clip's length, and a doubling, zooming back as it was; shift and back redo them.
TEST(AutomationViewTests, LengthChangesAreUndoneAndRedone) {
	Instruments world;
	ParamEditor editor(world, world.synth_clip, params::Kind::PATCHED, params::LOCAL_LPF_FREQ);
	for (int32_t x = 0; x < kDisplayWidth; ++x) {
		tap(x, (x * 5) % kDisplayHeight);
	}
	const std::array<int32_t, kDisplayWidth> drawn = editor.steps();
	press(button::SHIFT);
	automationView.horizontalEncoderAction(-1);
	release(button::SHIFT);
	finishAnimations();
	const int32_t shortened = world.synth_clip->loopLength;
	press(button::SHIFT);
	press(button::X_ENC);
	release(button::X_ENC);
	release(button::SHIFT);
	finishAnimations();
	const int32_t doubled = world.synth_clip->loopLength;
	undo();
	const int32_t undone_double = world.synth_clip->loopLength;
	const std::string undone_double_shown = misrendered({}, {});
	undo();
	const int32_t undone_shorten = world.synth_clip->loopLength;
	const bool drawn_again = editor.steps() == drawn;
	const std::string undone_shorten_shown = misrendered({}, {});
	redo();
	redo();

	LONGS_EQUAL(180, shortened);
	LONGS_EQUAL(360, doubled);
	LONGS_EQUAL(180, undone_double);
	STRCMP_EQUAL("", undone_double_shown.c_str());
	LONGS_EQUAL(192, undone_shorten);
	CHECK(drawn_again);
	STRCMP_EQUAL("", undone_shorten_shown.c_str());
	LONGS_EQUAL(360, world.synth_clip->loopLength);
	STRCMP_EQUAL("", misrendered({}, {}).c_str());
}

namespace {
// Playback on the internal clock, as pressing play starts it, for as long as this lives: the synth's clip alone, and
// no MIDI clock sent.
class Playback {
public:
	explicit Playback(Instruments& world) : world_(world), midi_clock_(playbackHandler.midiOutClockEnabled) {
		world.kit_clip->activeIfNoSolo = false;
		world.audio_clip->activeIfNoSolo = false;
		playbackHandler.midiOutClockEnabled = false;
		// The value playing, not one at a position edited in the clip view (View::setModRegion()).
		view.setModRegion();
		playbackHandler.setupPlaybackUsingInternalClock();
	}
	~Playback() {
		playbackHandler.endPlayback();
		playbackHandler.midiOutClockEnabled = midi_clock_;
		uiTimerManager.unsetTimer(TimerName::DISPLAY_AUTOMATION);
	}
	Playback(const Playback&) = delete;
	Playback& operator=(const Playback&) = delete;
	Playback(Playback&&) = delete;
	Playback& operator=(Playback&&) = delete;

	// Plays on for some samples, as the audio engine does: each tick actioned as it falls due
	// (AudioEngine::tickSongFinalizeWindows(), which the tests don't build), and the synth's automation interpolated
	// through each render window between them, as its render does (SoundInstrument::renderOutput()).
	void play(uint32_t samples) {
		const uint32_t end = AudioEngine::audioSampleTimer + samples;
		while (true) {
			auto next = static_cast<uint32_t>(playbackHandler.timeNextTimerTickBig >> 32);
			bool swung = false;
			if (playbackHandler.swungTickScheduled
			    && static_cast<int32_t>(playbackHandler.scheduledSwungTickTime - next) < 0) {
				next = playbackHandler.scheduledSwungTickTime;
				swung = true;
			}
			if (static_cast<int32_t>(next - AudioEngine::audioSampleTimer) <= 0) {
				if (swung) {
					playbackHandler.actionSwungTick();
					playbackHandler.scheduleSwungTick();
				}
				else {
					playbackHandler.actionTimerTick();
				}
				continue;
			}
			const auto window = std::min<uint32_t>(
			    {next - AudioEngine::audioSampleTimer, end - AudioEngine::audioSampleTimer, kRenderWindow});
			if (window == 0) {
				break;
			}
			std::array<char, MODEL_STACK_MAX_SIZE> memory{};
			ModelStackWithThreeMainThings* stack =
			    setupModelStackWithSong(memory.data(), world_.song)
			        ->addTimelineCounter(world_.synth_clip)
			        ->addOtherTwoThingsButNoNoteRow(world_.synth, &world_.synth_clip->paramManager);
			world_.synth_clip->paramManager.tickSamples(static_cast<int32_t>(window), stack);
			AudioEngine::audioSampleTimer += window;
		}
	}
	// What the UI timer does once the automation playing has changed a parameter of the knobs': it shows the value
	// in the automation editor (UITimerManager::routine(), TimerName::DISPLAY_AUTOMATION).
	static bool showAutomation() {
		view.handleParamAutomationNotice();
		const bool due = uiTimerManager.isTimerSet(TimerName::DISPLAY_AUTOMATION);
		automationView.displayAutomation();
		return due;
	}

private:
	// The samples the device renders at a time.
	static constexpr uint32_t kRenderWindow = 128;
	Instruments& world_;
	bool midi_clock_;
};
// The samples a tick takes at the Instruments' tempo, and a step's.
constexpr uint32_t kSamplesPerTick = 2205;
constexpr uint32_t kSamplesPerStep = 12 * kSamplesPerTick;
} // namespace

// Played back, a parameter drawn in steps takes each step's value as playback reaches it, which the display and the
// gold knobs' indicators show.
TEST(AutomationViewTests, PlaybackPlaysEachDrawnStep) {
	Instruments world;
	ParamEditor editor(world, world.synth_clip, params::Kind::PATCHED, params::LOCAL_LPF_FREQ);
	for (int32_t x = 0; x < kDisplayWidth; ++x) {
		tap(x, (x * 3) % kDisplayHeight);
	}
	const std::array<int32_t, kDisplayWidth> drawn = editor.steps();
	std::array<int32_t, kDisplayWidth> played{};
	std::array<bool, kDisplayWidth> shown_due{};
	std::array<std::string, kDisplayWidth> shown{};
	{
		Playback playback(world);
		for (int32_t x = 0; x < kDisplayWidth; ++x) {
			playback.play(x == 0 ? 1 : kSamplesPerStep);
			played.at(x) = editor.now();
			shown_due.at(x) = Playback::showAutomation();
			shown.at(x) = misrendered({}, {});
		}
	}

	for (int32_t x = 0; x < kDisplayWidth; ++x) {
		LONGS_EQUAL(kRowValues.at((x * 3) % kDisplayHeight), drawn.at(x));
		LONGS_EQUAL(drawn.at(x), played.at(x));
		STRCMP_EQUAL("", shown.at(x).c_str());
	}
	// Each step after the first changes the parameter, which the UI timer then shows.
	CHECK(shown_due[1]);
}

// Played back, a long press's ramp, drawn with interpolation on, rises smoothly through each step, at each step's start
// at the value drawn there.
TEST(AutomationViewTests, PlaybackPlaysALongPresssRampSmoothly) {
	Instruments world;
	ParamEditor editor(world, world.synth_clip, params::Kind::PATCHED, params::LOCAL_LPF_FREQ);
	automationView.padAction(0, 0, 127);
	automationView.padAction(15, 7, 127);
	automationView.padAction(15, 7, 0);
	automationView.padAction(0, 0, 0);
	const std::array<int32_t, kDisplayWidth> drawn = editor.steps();
	std::array<int32_t, kDisplayWidth> at_steps{};
	std::array<int32_t, kDisplayWidth> halfway{};
	std::string shown;
	{
		Playback playback(world);
		playback.play(1);
		for (int32_t x = 0; x < kDisplayWidth; ++x) {
			at_steps.at(x) = editor.now();
			playback.play(kSamplesPerStep / 2);
			halfway.at(x) = editor.now();
			playback.play(kSamplesPerStep / 2);
		}
		Playback::showAutomation();
		shown = misrendered({}, {});
	}

	for (int32_t x = 0; x < kDisplayWidth; ++x) {
		CHECK(std::abs(at_steps.at(x) - drawn.at(x)) <= 1);
		CHECK(halfway.at(x) > at_steps.at(x));
		if (x + 1 < kDisplayWidth) {
			CHECK(halfway.at(x) < drawn.at(x + 1));
		}
	}
	STRCMP_EQUAL("", shown.c_str());
}

// Recording ----------------------------------------------------------------------------------------------------------

// Record pressed, a gold knob turned during playback records its value from where it's turned, held until the next
// turn and, after the last, until record is pressed again. The value recorded last plays on past the next node, the
// clip value recorded where recording stopped, until the node after it, as a knob turned without recording overrides
// automation (AutoParam::processCurrentPos()); then playback follows what was recorded. The grid draws what was
// recorded throughout, and the gold knobs' indicators and the display show the value playing. Back undoes the
// recording, and shift and back redo it.
TEST(AutomationViewTests, AGoldKnobTurnedWhileRecordingIsRecordedAndPlayedBack) {
	Instruments world;
	ParamEditor editor(world, world.synth_clip, params::Kind::PATCHED, params::LOCAL_LPF_FREQ);
	const int32_t clip_value = editor.at(0);
	press(button::RECORD);
	release(button::RECORD);
	const bool recording = playbackHandler.recording == RecordingMode::NORMAL;
	int32_t turned_up = 0;
	int32_t turned_down = 0;
	std::array<std::string, 3> shown_recording{};
	bool stopped_recording = false;
	int32_t past_next_node = 0;
	std::array<int32_t, kDisplayWidth> played{};
	std::array<std::string, kDisplayWidth> shown_played{};
	{
		Playback playback(world);
		// Halfway through step 4, at tick 54, the knob turned up; halfway through step 10, at tick 126, down.
		playback.play(1 + (4 * kSamplesPerStep) + (kSamplesPerStep / 2));
		for (int32_t i = 0; i < 16; ++i) {
			automationView.modEncoderAction(0, 1);
		}
		turned_up = editor.now();
		Playback::showAutomation();
		shown_recording[0] = misrendered({}, {});
		playback.play(6 * kSamplesPerStep);
		for (int32_t i = 0; i < 32; ++i) {
			automationView.modEncoderAction(0, -1);
		}
		turned_down = editor.now();
		Playback::showAutomation();
		shown_recording[1] = misrendered({}, {});
		// Three steps on, at tick 162, record pressed again.
		playback.play(3 * kSamplesPerStep);
		press(button::RECORD);
		release(button::RECORD);
		stopped_recording = playbackHandler.recording == RecordingMode::OFF;
		Playback::showAutomation();
		shown_recording[2] = misrendered({}, {});
		// At tick 174, past the node recording stopped at.
		playback.play(kSamplesPerStep);
		past_next_node = editor.now();
		// Then the next loop, a step at a time from tick 6.
		playback.play(kSamplesPerStep);
		for (int32_t x = 0; x < kDisplayWidth; ++x) {
			playback.play(kSamplesPerStep);
			played.at(x) = editor.now();
			Playback::showAutomation();
			shown_played.at(x) = misrendered({}, {});
		}
	}
	const std::array<int32_t, kDisplayWidth> recorded = editor.steps();
	const std::array<int32_t, 2> around_turns{editor.at(53), editor.at(125)};
	automationView.displayAutomation(true);
	const std::string shown_stopped = misrendered({}, {});
	undo();
	const bool undone = !editor.automated() && editor.at(60) == clip_value;
	const std::string shown_undone = misrendered({}, {});
	redo();

	CHECK(recording);
	LONGS_EQUAL(clip_value + 16, turned_up);
	LONGS_EQUAL(turned_up - 32, turned_down);
	for (const std::string& shown : shown_recording) {
		STRCMP_EQUAL("", shown.c_str());
	}
	CHECK(stopped_recording);
	for (int32_t x = 0; x < kDisplayWidth; ++x) {
		int32_t expected = clip_value;
		if (x >= 5 && x <= 10) {
			expected = turned_up;
		}
		else if (x >= 11 && x <= 13) {
			expected = turned_down;
		}
		LONGS_EQUAL(expected, recorded.at(x));
	}
	LONGS_EQUAL(clip_value, around_turns[0]);
	LONGS_EQUAL(turned_up, editor.at(54));
	LONGS_EQUAL(turned_up, around_turns[1]);
	LONGS_EQUAL(turned_down, editor.at(126));
	LONGS_EQUAL(turned_down, editor.at(161));
	LONGS_EQUAL(clip_value, editor.at(174));
	LONGS_EQUAL(turned_down, past_next_node);
	for (int32_t x = 0; x < kDisplayWidth; ++x) {
		const int32_t pos = 6 + (x * 12);
		LONGS_EQUAL(pos < 54 ? turned_down : editor.at(pos), played.at(x));
		STRCMP_EQUAL("", shown_played.at(x).c_str());
	}
	STRCMP_EQUAL("", shown_stopped.c_str());
	CHECK(undone);
	STRCMP_EQUAL("", shown_undone.c_str());
	CHECK(editor.steps() == recorded);
	STRCMP_EQUAL("", misrendered({}, {}).c_str());
}
