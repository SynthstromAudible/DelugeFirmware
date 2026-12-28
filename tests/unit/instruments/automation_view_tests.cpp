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
#include "gui/ui/sound_editor.h"
#include "gui/ui/ui.h"
#include "gui/ui_timer_manager.h"
#include "gui/views/arranger_view.h"
#include "gui/views/automation_view.h"
#include "gui/views/instrument_clip_view.h"
#include "gui/views/session_view.h"
#include "gui/views/view.h"
#include "hid/button.h"
#include "hid/buttons.h"
#include "hid/display/oled.h"
#include "hid/led/pad_leds.h"
#include "instruments.h"
#include "memory/memory_allocator_interface.h"
#include "model/clip/clip_instance.h"
#include "model/instrument/midi_instrument.h"
#include "model/model_stack.h"
#include "model/note/note.h"
#include "model/note/note_row.h"
#include "modulation/midi/midi_param_collection.h"
#include "playback/mode/arrangement.h"
#include "playback/mode/session.h"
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
// The route from velocity to volume, which a sample drum has from the start (Sound::setupAsSample()).
int32_t velocityToVolume() {
	ParamDescriptor route;
	route.setToHaveParamAndSource(params::LOCAL_VOLUME, PatchSource::VELOCITY);
	return static_cast<int32_t>(route.data);
}
// Depth routes: a route controlling the depth of another, its source furthest from the parameter. The first envelope
// controlling the depth of the first global LFO's route to the synth's pan; and the first global LFO controlling the
// depth of a sample drum's route from velocity to volume.
int32_t envelopeToLfoToPan() {
	ParamDescriptor route;
	route.setToHaveParamAndTwoSources(params::LOCAL_PAN, PatchSource::LFO_GLOBAL_1, PatchSource::ENVELOPE_1);
	return static_cast<int32_t>(route.data);
}
int32_t lfoToVelocityToVolume() {
	ParamDescriptor route;
	route.setToHaveParamAndTwoSources(params::LOCAL_VOLUME, PatchSource::VELOCITY, PatchSource::LFO_GLOBAL_1);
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
		// Reached from the arranger, which marks the song as in it, so play plays the arrangement
		// (ArrangerView::focusRegained(), PlaybackHandler::decideOnCurrentPlaybackMode()).
		world.song->lastClipInstanceEnteredStartPos = 0;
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
		firmware_host::showNoUI();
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
	// What's wrong with where the parameter's automation nodes are, which must run strictly up from 0 to before a
	// length: empty if nothing. For the song's, whose loop is the largest position, the longest arrangement
	// (kMaxSequenceLength).
	[[nodiscard]] std::string nodesMisplaced(int32_t length) const {
		std::array<char, MODEL_STACK_MAX_SIZE> memory{};
		ModelStackWithAutoParam* param = lane(memory);
		std::string wrong;
		for (int32_t i = 0; param->autoParam != nullptr && i < param->autoParam->nodeCount(); ++i) {
			const int32_t pos = param->autoParam->nodeAt(i)->pos;
			if (pos < 0 || pos >= length || (i > 0 && pos <= param->autoParam->nodeAt(i - 1)->pos)) {
				wrong +=
				    "node " + std::to_string(i) + " at " + std::to_string(pos) + " of " + std::to_string(length) + "; ";
			}
		}
		return wrong;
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
		// A route is chosen with its source furthest from the parameter, which names it
		// (AutomationView::handleParameterSelection()).
		if (kind == params::Kind::PATCH_CABLE) {
			ParamDescriptor route;
			route.data = static_cast<uint32_t>(id);
			clip_->lastSelectedPatchSource = route.getBottomLevelSource();
		}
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
// A pad whose step is the clip's whole length, as a clip one step long has, sets the step as automation, leaving the
// clip's value as it was. A step covering the whole loop set the clip's value instead, leaving the parameter
// unautomated, as a gold knob turned with no pad held does.
TEST(AutomationViewTests, APadWhoseStepIsTheWholeClipAutomatesIt) {
	Instruments world;
	ParamEditor editor(world, world.synth_clip, params::Kind::PATCHED, params::LOCAL_LPF_FREQ, 12);
	const int32_t clip_value = editor.other(params::Kind::PATCHED, params::LOCAL_LPF_FREQ)->getClipValue();
	automationView.padAction(0, 7, 127);
	automationView.padAction(0, 7, 0);

	CHECK(editor.automated());
	LONGS_EQUAL(kRowValues.at(7), editor.at(0));
	LONGS_EQUAL(kRowValues.at(7), editor.at(11));
	LONGS_EQUAL(clip_value, editor.other(params::Kind::PATCHED, params::LOCAL_LPF_FREQ)->getClipValue());
}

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
	const int32_t hpf_before = hpf->getValueAtPos(100, world.synth_clip->loopLength);
	const std::array<int32_t, kDisplayWidth> before = editor.steps();
	press(button::Y_ENC);
	automationView.horizontalEncoderAction(1);
	release(button::Y_ENC);
	const std::array<int32_t, kDisplayWidth> after = editor.steps();

	for (int32_t x = 0; x < kDisplayWidth; ++x) {
		LONGS_EQUAL(before.at((x + kDisplayWidth - 1) % kDisplayWidth), after.at(x));
	}
	LONGS_EQUAL(hpf_before, hpf->getValueAtPos(100, world.synth_clip->loopLength));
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

// In the arrangement's editor, the song's automation pasted at the arrangement's start, over a value there other than
// the one copied, stays within the longest arrangement, so time inserted at the start in the arranger moves all of it a
// step later. The paste kept the value before it with a node a tick before the start, which it wrapped round to the
// song's last tick, 2147483646, as in a clip's loop, though the song's doesn't loop round (Song::getLoopLength()).
// Inserting time then took that node past the largest position, to a negative one, and the parameter's next edit froze
// (E441).
TEST(AutomationViewTests, TheSongsAutomationPastedAtTheStartMovesWithTimeInsertedInTheArranger) {
	Instruments world;
	ParamEditor editor(world, params::Kind::UNPATCHED_GLOBAL, params::UNPATCHED_LPF_FREQ);
	for (int32_t x = 0; x < kDisplayWidth; ++x) {
		tap(x, (x * 3) % kDisplayHeight);
	}
	const std::array<int32_t, kDisplayWidth> copied = editor.steps();
	press(button::LEARN);
	automationView.modEncoderButtonAction(0, true);
	automationView.modEncoderButtonAction(0, false);
	release(button::LEARN);
	tap(0, kDisplayHeight - 1);
	press(button::SHIFT);
	press(button::LEARN);
	automationView.modEncoderButtonAction(0, true);
	automationView.modEncoderButtonAction(0, false);
	release(button::LEARN);
	release(button::SHIFT);
	const std::array<int32_t, kDisplayWidth> pasted = editor.steps();
	const std::string pasted_nodes = editor.nodesMisplaced(kMaxSequenceLength);

	// To the arranger, where shift and the horizontal encoder insert a step of time at the start, and back.
	press(button::CLIP_VIEW);
	release(button::CLIP_VIEW);
	finishAnimations();
	const bool in_arranger = getRootUI() == &arrangerView;
	press(button::SHIFT);
	arrangerView.horizontalEncoderAction(1);
	release(button::SHIFT);
	const int32_t instance_pos = world.synth->clipInstances.getElement(0)->pos;
	press(button::CLIP_VIEW);
	release(button::CLIP_VIEW);
	finishAnimations();

	CHECK(copied == pasted);
	STRCMP_EQUAL("", pasted_nodes.c_str());
	CHECK(in_arranger);
	LONGS_EQUAL(12, instance_pos);
	CHECK(getRootUI() == &automationView);
	CHECK(automationView.onArrangerView);
	STRCMP_EQUAL("", editor.nodesMisplaced(kMaxSequenceLength).c_str());
	const std::array<int32_t, kDisplayWidth> inserted = editor.steps();
	for (int32_t x = 1; x < kDisplayWidth; ++x) {
		LONGS_EQUAL(copied.at(x - 1), inserted.at(x));
	}
	STRCMP_EQUAL("", misrendered({}, {}).c_str());
}

// Deleting ------------------------------------------------------------------------------------------------------------

// Shift and a gold knob's press delete the shown parameter's automation, leaving it at the clip value under it.
TEST(AutomationViewTests, ShiftAndAGoldKnobsPressDeleteAutomation) {
	Instruments world;
	ParamEditor editor(world, world.synth_clip, params::Kind::PATCHED, params::LOCAL_LPF_FREQ);
	const int32_t clip_value = editor.at(0);
	tap(1, 2);
	tap(6, 5);
	const bool was_automated = editor.automated();
	press(button::SHIFT);
	automationView.modEncoderButtonAction(0, true);
	automationView.modEncoderButtonAction(0, false);
	release(button::SHIFT);

	CHECK(was_automated);
	CHECK_FALSE(editor.automated());
	LONGS_EQUAL(clip_value, editor.at(0));
	STRCMP_EQUAL("", misrendered({}, {}).c_str());
}

// The horizontal encoder held and back pressed delete the shown parameter's automation too.
TEST(AutomationViewTests, TheHorizontalEncoderAndBackDeleteAutomation) {
	Instruments world;
	ParamEditor editor(world, world.synth_clip, params::Kind::PATCHED, params::LOCAL_LPF_FREQ);
	const int32_t clip_value = editor.at(0);
	tap(1, 2);
	tap(6, 5);
	press(button::X_ENC);
	press(button::BACK);
	release(button::BACK);
	release(button::X_ENC);

	CHECK_FALSE(editor.automated());
	LONGS_EQUAL(clip_value, editor.at(0));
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

// A MIDI clip's arpeggiator and randomizer parameters follow its CCs as select turns, and come before the first turning
// back. The gate's ID is also a CC's, which is neither shown nor edited for it. The overview's pads are all CCs.
TEST(AutomationViewTests, SelectReachesAMidiClipsArpeggiatorAfterItsCCs) {
	Instruments world;
	InstrumentClip* clip = world.addMidiClip();
	ParamEditor editor(world, clip, params::Kind::MIDI, 0);
	automationView.selectEncoderAction(-1);
	CHECK(clip->lastSelectedParamKind == params::Kind::UNPATCHED_GLOBAL);
	LONGS_EQUAL(params::UNPATCHED_ARP_SEQUENCE_LENGTH, clip->lastSelectedParamID);
	automationView.selectEncoderAction(1);
	CHECK(clip->lastSelectedParamKind == params::Kind::MIDI);
	LONGS_EQUAL(0, clip->lastSelectedParamID);

	automationView.selectEncoderAction(-1);
	int32_t arp_params = 1;
	while (clip->lastSelectedParamID != params::UNPATCHED_ARP_GATE && arp_params < 20) {
		automationView.selectEncoderAction(-1);
		CHECK(clip->lastSelectedParamKind == params::Kind::UNPATCHED_GLOBAL);
		CHECK(clip->lastSelectedParamID != params::UNPATCHED_REVERSE_PROBABILITY);
		++arp_params;
	}
	LONGS_EQUAL(14, arp_params);
	// A fast turn passes as many as it turned.
	automationView.selectEncoderAction(3);
	LONGS_EQUAL(params::UNPATCHED_SPREAD_VELOCITY, clip->lastSelectedParamID);
	automationView.selectEncoderAction(-3);
	LONGS_EQUAL(params::UNPATCHED_ARP_GATE, clip->lastSelectedParamID);
	tap(2, 7);
	const std::string gate = misrendered({}, {});
	CHECK(clip->paramManager.getUnpatchedParamSet()->params[params::UNPATCHED_ARP_GATE].isAutomated());
	CHECK(clip->paramManager.getMIDIParamCollection()->params.getParamFromCC(params::UNPATCHED_ARP_GATE) == nullptr);
	STRCMP_EQUAL("", gate.c_str());

	press(button::AFFECT_ENTIRE);
	release(button::AFFECT_ENTIRE);
	CHECK(automationView.onAutomationOverview());
	STRCMP_EQUAL("", overviewMisrendered({}).c_str());
}

// A CV clip's arpeggiator parameters follow its three expression parameters as select turns, and its overview has the
// gate where a synth's has.
TEST(AutomationViewTests, SelectAndTheOverviewReachACvClipsArpeggiator) {
	constexpr std::array<int32_t, 2> kArpGatePad{11, 2};
	Instruments world;
	InstrumentClip* clip = world.addCvClip();
	ParamEditor editor(world, clip, params::Kind::EXPRESSION, Expression::Z_PRESSURE);
	automationView.selectEncoderAction(1);
	CHECK(clip->lastSelectedParamKind == params::Kind::UNPATCHED_GLOBAL);
	LONGS_EQUAL(params::UNPATCHED_ARP_RATE, clip->lastSelectedParamID);
	automationView.selectEncoderAction(-1);
	CHECK(clip->lastSelectedParamKind == params::Kind::EXPRESSION);
	LONGS_EQUAL(Expression::Z_PRESSURE, clip->lastSelectedParamID);
	// A fast turn passes as many as it turned, from one kind to the other and past the end of the list.
	automationView.selectEncoderAction(2);
	CHECK(clip->lastSelectedParamKind == params::Kind::UNPATCHED_GLOBAL);
	LONGS_EQUAL(params::UNPATCHED_ARP_GATE, clip->lastSelectedParamID);
	automationView.selectEncoderAction(-5);
	CHECK(clip->lastSelectedParamKind == params::Kind::UNPATCHED_GLOBAL);
	LONGS_EQUAL(params::UNPATCHED_ARP_SEQUENCE_LENGTH, clip->lastSelectedParamID);

	press(button::AFFECT_ENTIRE);
	release(button::AFFECT_ENTIRE);
	CHECK(automationView.onAutomationOverview());
	tap(kArpGatePad[0], kArpGatePad[1]);
	CHECK(clip->lastSelectedParamKind == params::Kind::UNPATCHED_GLOBAL);
	LONGS_EQUAL(params::UNPATCHED_ARP_GATE, clip->lastSelectedParamID);
	tap(2, 7);
	STRCMP_EQUAL("", misrendered({}, {}).c_str());
	press(button::AFFECT_ENTIRE);
	release(button::AFFECT_ENTIRE);
	STRCMP_EQUAL("", overviewMisrendered({kArpGatePad}).c_str());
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

// AFFECT ENTIRE pressed with a drum's route shown opens the kit's overview. On the way, the gold knobs' indicators show
// the selection with the kit's parameters, where a drum's route must find nothing rather than read the kit's own
// parameters at the route's id, a negative index far before their start: on the device, with an FM drum's route from
// velocity to its second envelope's decay, that froze the firmware (View::setKnobIndicatorLevels(),
// Kit::getModelStackWithParam()). Here the read can go unnoticed, so the lookup is checked too. An ordinary route and a
// depth route.
TEST(AutomationViewTests, AffectEntirePressedOnADrumsRouteOpensTheKitsOverview) {
	for (const int32_t route : {velocityToVolume(), lfoToVelocityToVolume()}) {
		Instruments world;
		world.kit->selectedDrum = world.drum;
		world.kit_clip->affectEntire = false;
		ParamEditor editor(world, world.kit_clip, params::Kind::PATCH_CABLE, route);
		const std::string shown = misrendered({}, {});
		press(button::AFFECT_ENTIRE);
		release(button::AFFECT_ENTIRE);
		std::array<char, MODEL_STACK_MAX_SIZE> memory{};
		ModelStackWithAutoParam* found =
		    automationView.getModelStackWithParamForClip(currentSong->setupModelStackWithCurrentClip(memory.data()),
		                                                 world.kit_clip, route, params::Kind::PATCH_CABLE);

		STRCMP_EQUAL("", shown.c_str());
		CHECK(world.kit_clip->affectEntire);
		POINTERS_EQUAL(nullptr, found);
		CHECK(automationView.onAutomationOverview());
		STRCMP_EQUAL("", overviewMisrendered({}).c_str());
	}
}

// A parameter looked up in a clip finds nothing where the clip's output hasn't that kind of parameter, or none at the
// id: not another of its parameters, nor its collection without a parameter, which is how a route or CC the clip
// hasn't yet is shown, its value read at the id. A selection left from another context reached such lookups (AFFECT
// ENTIRE pressed with a drum's route shown, a clip changed to another output type); these are the lookups themselves.
// A CV clip's expression parameters are looked up first, as its automation overview does, which creates them.
TEST(AutomationViewTests, ALookupFindsNothingOutsideItsOutputsParameters) {
	Instruments world;
	InstrumentClip* cv = world.addCvClip();
	struct Lookup {
		Clip* clip;
		params::Kind kind;
		int32_t id;
		const char* what;
	};
	const std::array<Lookup, 5> lookups{{
	    {world.audio_clip, params::Kind::PATCHED, params::LOCAL_LPF_FREQ, "an audio clip's patched parameter"},
	    {world.audio_clip, params::Kind::PATCH_CABLE, lfoToPan(), "an audio clip's route"},
	    {world.synth_clip, params::Kind::PATCHED, lfoToPan(), "a synth's patched parameter at a route's id"},
	    {world.synth_clip, params::Kind::UNPATCHED_SOUND, lfoToPan(), "a synth's unpatched parameter at a route's id"},
	    {cv, params::Kind::PATCHED, params::LOCAL_LPF_FREQ, "a CV clip's patched parameter"},
	}};
	std::string found;
	for (const Lookup& lookup : lookups) {
		world.song->setCurrentClip(lookup.clip);
		std::array<char, MODEL_STACK_MAX_SIZE> memory{};
		ModelStackWithTimelineCounter* stack =
		    setupModelStackWithTimelineCounter(memory.data(), currentSong, lookup.clip);
		if (lookup.clip == cv) {
			automationView.getModelStackWithParamForClip(stack, cv, Expression::Z_PRESSURE, params::Kind::EXPRESSION);
		}
		ModelStackWithAutoParam* param =
		    automationView.getModelStackWithParamForClip(stack, lookup.clip, lookup.id, lookup.kind);
		if (param != nullptr && (param->autoParam != nullptr || param->paramCollection != nullptr)) {
			found += std::string(lookup.what) + "; ";
		}
	}
	world.song->setCurrentClip(nullptr);

	STRCMP_EQUAL("", found.c_str());
}

// A clip whose automation editor was left on a synth's parameter, then changed to another kind of output in the song
// view, opens on its automation overview: the parameter isn't the new output's. Changed to CV, entering the clip
// looked the synth's parameter up in the CV clip's, which has no patched parameters, as the song view drew the
// automation view for its zoom into the clip: E411 on every build (ParamManager::getPatchedParamSetSummary()). Changed
// to MIDI, it opened a CC numbered as the parameter.
TEST(AutomationViewTests, AClipChangedToAnotherOutputTypeInTheSongViewOpensItsAutomationOverview) {
	for (const auto& [type, output_type] :
	     {std::pair{button::CV, OutputType::CV}, std::pair{button::MIDI, OutputType::MIDI_OUT}}) {
		Instruments world;
		struct Leave {
			~Leave() {
				view.setActiveModControllableTimelineCounter(nullptr);
				currentUIMode = UI_MODE_NONE;
				currentSong->setCurrentClip(nullptr);
				firmware_host::showNoUI();
			}
		} leave;
		InstrumentClip* clip = world.synth_clip;
		// The synth's LPF frequency chosen on the clip's automation overview, which drawn gives the clip its expression
		// parameters, as on the device; then the song view, the clip's automation view the one it opens in.
		{
			ParamEditor editor(world, clip, params::Kind::PATCHED, params::LOCAL_HPF_FREQ);
			automationView.initParameterSelection();
			const std::string overview = overviewMisrendered({});
			tap(kLpfPad[0], kLpfPad[1]);
			STRCMP_EQUAL("", overview.c_str());
			LONGS_EQUAL(params::LOCAL_LPF_FREQ, clip->lastSelectedParamID);
		}
		clip->onAutomationClipView = true;
		clip->lastSelectedOutputType = OutputType::SYNTH;
		deluge::gui::setRootUILowLevel(&sessionView);
		int32_t y = 0;
		while (y < kDisplayHeight && sessionView.getClipOnScreen(y) != clip) {
			++y;
		}
		CHECK(y < kDisplayHeight);
		// Its pad held, and the output's button pressed.
		sessionView.padAction(0, y, 127);
		press(type);
		release(type);
		sessionView.padAction(0, y, 0);
		const OutputType changed_to = clip->output->type;
		// Its pad tapped: the song view zooms into the clip.
		sessionView.padAction(0, y, 127);
		sessionView.padAction(0, y, 0);

		CHECK(changed_to == output_type);
		POINTERS_EQUAL(clip, getCurrentClip());
		CHECK(automationView.onAutomationOverview());
	}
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

// Issue #5469: once the clip last entered is deleted, the song has no current clip. The arranger's automation view
// edits the song's parameters, so it opens, chooses one, scrolls, zooms and edits without a clip, and goes back.
TEST(AutomationViewTests, TheArrangementsEditorWorksWithNoClipEntered) {
	Instruments world;
	// An arrangement two pages long, of the synth's clip, and no clip entered.
	const int32_t i = world.synth->clipInstances.insertAtKey(0);
	ClipInstance* instance = world.synth->clipInstances.getElement(i);
	instance->length = 384;
	instance->clip = world.synth_clip;
	world.song->setCurrentClip(nullptr);
	world.song->xZoom[NAVIGATION_ARRANGEMENT] = 12;
	world.song->xScroll[NAVIGATION_ARRANGEMENT] = 0;
	deluge::gui::setRootUILowLevel(&arrangerView);
	arrangerView.opened();
	struct Leave {
		~Leave() {
			view.setActiveModControllableTimelineCounter(nullptr);
			automationView.initPadSelection();
			automationView.onArrangerView = false;
			firmware_host::showNoUI();
		}
	} leave;

	press(button::CLIP_VIEW);
	release(button::CLIP_VIEW);
	finishAnimations();
	CHECK(getRootUI() == &automationView);
	CHECK(automationView.onArrangerView);
	// Decimation, by its shortcut pad.
	tap(6, 5);
	CHECK(automationView.inAutomationEditor());
	LONGS_EQUAL(params::UNPATCHED_SAMPLE_RATE_REDUCTION, world.song->lastSelectedParamID);
	scroll(1);
	LONGS_EQUAL(192, world.song->xScroll[NAVIGATION_ARRANGEMENT]);
	// The second page's third step, to the top.
	tap(2, 7);
	{
		std::array<char, MODEL_STACK_MAX_SIZE> memory{};
		ModelStackWithThreeMainThings* stack = currentSong->setupModelStackWithSongAsTimelineCounter(memory.data());
		ModelStackWithAutoParam* param = currentSong->getModelStackWithParam(stack, currentSong->lastSelectedParamID);
		CHECK(param->autoParam->isAutomated());
		LONGS_EQUAL(128, param->paramCollection->paramValueToKnobPos(
		                     param->autoParam->getValuePossiblyAtPos(192 + (2 * 12), param), param)
		                     + kKnobPosOffset);
	}
	// Back undoes it.
	undo();
	{
		std::array<char, MODEL_STACK_MAX_SIZE> memory{};
		ModelStackWithThreeMainThings* stack = currentSong->setupModelStackWithSongAsTimelineCounter(memory.data());
		CHECK(!currentSong->getModelStackWithParam(stack, currentSong->lastSelectedParamID)->autoParam->isAutomated());
	}
	scroll(-1);
	LONGS_EQUAL(0, world.song->xScroll[NAVIGATION_ARRANGEMENT]);
	zoom(1);
	LONGS_EQUAL(6, world.song->xZoom[NAVIGATION_ARRANGEMENT]);
	// The next of the song's parameters, by the select encoder.
	automationView.selectEncoderAction(1);
	CHECK(world.song->lastSelectedParamID != params::UNPATCHED_SAMPLE_RATE_REDUCTION);
	STRCMP_EQUAL("", misrendered({}, {}).c_str());

	press(button::CLIP_VIEW);
	release(button::CLIP_VIEW);
	finishAnimations();
	CHECK(getRootUI() == &arrangerView);
}

// Shift and the horizontal encoder change a clip's length in the clip's automation view. The arranger's edits the
// song's parameters, so they leave the clip last entered as it is.
TEST(AutomationViewTests, ShiftAndTheHorizontalEncoderLeaveTheClipLastEnteredAlone) {
	Instruments world;
	ParamEditor editor(world, params::Kind::UNPATCHED_GLOBAL, params::UNPATCHED_LPF_FREQ);
	const int32_t length = world.synth_clip->loopLength;
	press(button::SHIFT);
	scroll(1);
	release(button::SHIFT);
	LONGS_EQUAL(length, world.synth_clip->loopLength);
	STRCMP_EQUAL("", misrendered({}, {}).c_str());
}

namespace {
// The arranger's automation view entered with no current clip, as once the clip last entered is deleted (#5469), on
// an arrangement two pages long of the synth's clip, and the song's decimation chosen by its shortcut pad.
class NoClipEntered {
public:
	explicit NoClipEntered(Instruments& world) {
		const int32_t i = world.synth->clipInstances.insertAtKey(0);
		ClipInstance* instance = world.synth->clipInstances.getElement(i);
		instance->length = 384;
		instance->clip = world.synth_clip;
		world.song->setCurrentClip(nullptr);
		world.song->xZoom[NAVIGATION_ARRANGEMENT] = 12;
		world.song->xScroll[NAVIGATION_ARRANGEMENT] = 0;
		automationView.initPadSelection();
		automationView.padSelectionOn = false;
		automationView.interpolation = FlashStorage::automationInterpolate;
		deluge::gui::setRootUILowLevel(&arrangerView);
		arrangerView.opened();
		press(button::CLIP_VIEW);
		release(button::CLIP_VIEW);
		finishAnimations();
		tap(6, 5);
	}
	~NoClipEntered() {
		if (automationView.copiedParamAutomation.nodes != nullptr) {
			delugeDealloc(automationView.copiedParamAutomation.nodes);
			automationView.copiedParamAutomation = {};
		}
		soundEditor.currentSound = nullptr;
		soundEditor.currentModControllable = nullptr;
		soundEditor.currentParamManager = nullptr;
		view.setActiveModControllableTimelineCounter(nullptr);
		automationView.initPadSelection();
		automationView.padSelectionOn = false;
		automationView.onArrangerView = false;
		firmware_host::showNoUI();
	}
	NoClipEntered(const NoClipEntered&) = delete;
	NoClipEntered& operator=(const NoClipEntered&) = delete;
	NoClipEntered(NoClipEntered&&) = delete;
	NoClipEntered& operator=(NoClipEntered&&) = delete;

	// A song's parameter's knob position, 0 to 128, at a position, as its automation plays it.
	[[nodiscard]] static int32_t at(int32_t id, int32_t pos) {
		std::array<char, MODEL_STACK_MAX_SIZE> memory{};
		ModelStackWithAutoParam* param = lane(memory, id);
		return param->paramCollection->paramValueToKnobPos(param->autoParam->getValuePossiblyAtPos(pos, param), param)
		       + kKnobPosOffset;
	}
	[[nodiscard]] static bool automated(int32_t id) {
		std::array<char, MODEL_STACK_MAX_SIZE> memory{};
		return lane(memory, id)->autoParam->isAutomated();
	}

private:
	static ModelStackWithAutoParam* lane(std::array<char, MODEL_STACK_MAX_SIZE>& memory, int32_t id) {
		ModelStackWithThreeMainThings* stack = currentSong->setupModelStackWithSongAsTimelineCounter(memory.data());
		return currentSong->getModelStackWithParam(stack, id);
	}
};
constexpr int32_t kDecimation = params::UNPATCHED_SAMPLE_RATE_REDUCTION;
constexpr int32_t kBitcrushing = params::UNPATCHED_BITCRUSHING;
// Bitcrushing's shortcut pad, held with shift (params::unpatchedGlobalParamShortcuts).
constexpr std::array<int32_t, 2> kBitcrushingPad{6, 6};
} // namespace

// With no clip entered, the horizontal encoder held and back pressed on the overview clear the song's automation.
TEST(AutomationViewTests, TheArrangementsOverviewClearsWithNoClipEntered) {
	Instruments world;
	NoClipEntered entered(world);
	tap(2, 7);
	const bool was_automated = NoClipEntered::automated(kDecimation);
	press(button::SHIFT);
	press(button::CLIP_VIEW);
	release(button::CLIP_VIEW);
	release(button::SHIFT);
	const bool overview = automationView.onAutomationOverview();
	press(button::X_ENC);
	press(button::BACK);
	release(button::BACK);
	release(button::X_ENC);

	CHECK(was_automated);
	CHECK(overview);
	CHECK(getRootUI() == &automationView);
	CHECK_FALSE(NoClipEntered::automated(kDecimation));
}

// With no clip entered, select's press opens the song's menu.
TEST(AutomationViewTests, SelectOpensTheSongsMenuWithNoClipEntered) {
	Instruments world;
	NoClipEntered entered(world);
	press(button::SELECT_ENC);
	release(button::SELECT_ENC);

	CHECK(getCurrentUI() == &soundEditor);
}

// With no clip entered, learn and the horizontal encoder's press copy and paste the song's automation.
TEST(AutomationViewTests, LearnAndTheHorizontalEncodersPressCopyAndPasteWithNoClipEntered) {
	Instruments world;
	NoClipEntered entered(world);
	for (int32_t x = 0; x < kDisplayWidth; ++x) {
		tap(x, (x * 5) % kDisplayHeight);
	}
	press(button::LEARN);
	press(button::X_ENC);
	release(button::X_ENC);
	release(button::LEARN);
	press(button::SHIFT);
	tap(kBitcrushingPad[0], kBitcrushingPad[1]);
	press(button::LEARN);
	press(button::X_ENC);
	release(button::X_ENC);
	release(button::LEARN);
	release(button::SHIFT);

	LONGS_EQUAL(kBitcrushing, world.song->lastSelectedParamID);
	for (int32_t x = 0; x < kDisplayWidth; ++x) {
		LONGS_EQUAL(NoClipEntered::at(kDecimation, x * 12), NoClipEntered::at(kBitcrushing, x * 12));
	}
	STRCMP_EQUAL("", misrendered({}, {}).c_str());
}

// With no clip entered, learn and a gold knob's press copy and paste the song's automation, and shift and one delete
// it.
TEST(AutomationViewTests, AGoldKnobsPressCopiesPastesAndDeletesWithNoClipEntered) {
	Instruments world;
	NoClipEntered entered(world);
	for (int32_t x = 0; x < kDisplayWidth; ++x) {
		tap(x, (x * 3) % kDisplayHeight);
	}
	press(button::LEARN);
	automationView.modEncoderButtonAction(0, true);
	automationView.modEncoderButtonAction(0, false);
	release(button::LEARN);
	press(button::SHIFT);
	tap(kBitcrushingPad[0], kBitcrushingPad[1]);
	press(button::LEARN);
	automationView.modEncoderButtonAction(1, true);
	automationView.modEncoderButtonAction(1, false);
	release(button::LEARN);
	release(button::SHIFT);
	bool pasted = true;
	for (int32_t x = 0; x < kDisplayWidth; ++x) {
		pasted = pasted && NoClipEntered::at(kDecimation, x * 12) == NoClipEntered::at(kBitcrushing, x * 12);
	}
	press(button::SHIFT);
	automationView.modEncoderButtonAction(0, true);
	automationView.modEncoderButtonAction(0, false);
	release(button::SHIFT);

	CHECK(pasted);
	CHECK_FALSE(NoClipEntered::automated(kBitcrushing));
	CHECK(NoClipEntered::automated(kDecimation));
	STRCMP_EQUAL("", misrendered({}, {}).c_str());
}

// With no clip entered, a long press ramps the song's parameter between its two pads.
TEST(AutomationViewTests, ALongPressRampsWithNoClipEntered) {
	Instruments world;
	NoClipEntered entered(world);
	automationView.padAction(0, 0, 127);
	automationView.padAction(7, 7, 127);
	const std::string held = misrendered({0, 7}, {});
	automationView.padAction(7, 7, 0);
	automationView.padAction(0, 0, 0);

	LONGS_EQUAL(0, NoClipEntered::at(kDecimation, 0));
	LONGS_EQUAL(128, NoClipEntered::at(kDecimation, (8 * 12) - 1));
	STRCMP_EQUAL("", held.c_str());
	STRCMP_EQUAL("", misrendered({}, {}).c_str());
}

// With no clip entered, a long press in pad selection mode selects two pads.
TEST(AutomationViewTests, ALongPressInPadSelectionModeSelectsTwoPadsWithNoClipEntered) {
	Instruments world;
	NoClipEntered entered(world);
	tap(4, 6);
	press(button::SHIFT);
	tap(0, kPadSelectionPadY);
	release(button::SHIFT);
	automationView.padAction(2, 0, 127);
	automationView.padAction(9, 0, 127);
	automationView.padAction(9, 0, 0);
	automationView.padAction(2, 0, 0);

	CHECK(automationView.multiPadPressSelected);
	STRCMP_EQUAL("", misrendered({2, 9}, {2, 9}).c_str());
}

// With no clip entered, the vertical encoder held and the horizontal turned shift the song's automation a step along
// the arrangement.
TEST(AutomationViewTests, ShiftingWorksWithNoClipEntered) {
	Instruments world;
	NoClipEntered entered(world);
	for (int32_t x = 0; x < kDisplayWidth; ++x) {
		tap(x, x % kDisplayHeight);
	}
	std::array<int32_t, kDisplayWidth> before{};
	for (int32_t x = 0; x < kDisplayWidth; ++x) {
		before.at(x) = NoClipEntered::at(kDecimation, x * 12);
	}
	press(button::Y_ENC);
	automationView.horizontalEncoderAction(1);
	release(button::Y_ENC);

	for (int32_t x = 1; x < kDisplayWidth; ++x) {
		LONGS_EQUAL(before.at(x - 1), NoClipEntered::at(kDecimation, x * 12));
	}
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
		firmware_host::showNoUI();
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
	firmware_host::showNoUI();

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

// A row made longer than its clip lets the editor scroll to a page past the clip's end, which it greys. Automation
// pasted there has nowhere in the clip to go, so the editor says it can't paste and pastes nothing, leaving no node
// past the clip's end for the next pad pressed to find ("iiii", AutoParam::homogenizeRegion()). The clip is 15 steps
// long, so that page starts a step past its end. The nodes are checked before that pad is pressed, so a failure leaves
// no pad held for the next test.
TEST(AutomationViewTests, PastingOnAPagePastTheClipsEndPastesNothing) {
	Instruments world;
	ParamEditor editor(world, world.synth_clip, params::Kind::PATCHED, params::LOCAL_LPF_FREQ, 180);
	for (int32_t x = 0; x < 15; ++x) {
		tap(x, x % kDisplayHeight);
	}
	press(button::LEARN);
	automationView.modEncoderButtonAction(0, true);
	automationView.modEncoderButtonAction(0, false);
	release(button::LEARN);
	// To the clip view, where an audition pad held and the horizontal encoder turned make its row two steps longer
	// than the clip (InstrumentClipView::editNoteRowLength()), and back to the automation view's overview.
	press(button::CLIP_VIEW);
	release(button::CLIP_VIEW);
	finishAnimations();
	const bool in_clip_view = deluge::gui::getRootUI() == &instrumentClipView;
	instrumentClipView.padAction(kDisplayWidth + 1, 3, 127);
	instrumentClipView.horizontalEncoderAction(2);
	instrumentClipView.padAction(kDisplayWidth + 1, 3, 0);
	finishAnimations();
	press(button::CLIP_VIEW);
	release(button::CLIP_VIEW);
	finishAnimations();
	tap(kLpfPad[0], kLpfPad[1]);
	const bool in_editor = automationView.inAutomationEditor();
	const std::array<int32_t, kDisplayWidth> before = editor.steps();
	scroll(1);
	const int32_t page_start = world.song->xScroll[NAVIGATION_CLIP];
	firmware_host::popupTextShown().clear();
	press(button::SHIFT);
	press(button::LEARN);
	automationView.modEncoderButtonAction(0, true);
	automationView.modEncoderButtonAction(0, false);
	release(button::LEARN);
	release(button::SHIFT);
	const AutoParam* lpf = editor.other(params::Kind::PATCHED, params::LOCAL_LPF_FREQ);
	int32_t last_node = -1;
	for (int32_t i = 0; i < lpf->nodeCount(); ++i) {
		last_node = std::max(last_node, lpf->nodeAt(i)->pos);
	}
	CHECK(in_clip_view);
	CHECK(in_editor);
	LONGS_EQUAL(192, page_start);
	CHECK(last_node < 180);
	CHECK(before == editor.steps());
	STRCMP_EQUAL("Can't paste automation", firmware_host::popupTextShown().c_str());
	scroll(-1);
	tap(2, 5);

	LONGS_EQUAL(kRowValues[5], editor.at(24));
	STRCMP_EQUAL("", misrendered({}, {}).c_str());
}

// The clip view scrolls past the clip's end too, to a longer row's. Learn and a gold knob's press, with shift, paste
// there the automation the gold knob's parameter had copied, and as in the editor, nothing lands in the clip: the
// clip view says it can't paste and pastes nothing. The gold knobs are on LPF resonance and frequency (mode 1).
TEST(AutomationViewTests, PastingInTheClipViewOnAPagePastTheClipsEndPastesNothing) {
	Instruments world;
	ParamEditor editor(world, world.synth_clip, params::Kind::PATCHED, params::LOCAL_LPF_FREQ, 180);
	for (int32_t x = 0; x < 15; ++x) {
		tap(x, x % kDisplayHeight);
	}
	press(button::CLIP_VIEW);
	release(button::CLIP_VIEW);
	finishAnimations();
	const bool in_clip_view = deluge::gui::getRootUI() == &instrumentClipView;
	*world.synth->getModKnobMode() = 1;
	press(button::LEARN);
	instrumentClipView.modEncoderButtonAction(1, true);
	instrumentClipView.modEncoderButtonAction(1, false);
	release(button::LEARN);
	const bool copied = instrumentClipView.copiedParamAutomation.nodes != nullptr;
	instrumentClipView.padAction(kDisplayWidth + 1, 3, 127);
	instrumentClipView.horizontalEncoderAction(2);
	instrumentClipView.padAction(kDisplayWidth + 1, 3, 0);
	finishAnimations();
	const std::array<int32_t, kDisplayWidth> before = editor.steps();
	instrumentClipView.horizontalEncoderAction(1);
	finishAnimations();
	const int32_t page_start = world.song->xScroll[NAVIGATION_CLIP];
	firmware_host::popupTextShown().clear();
	press(button::SHIFT);
	press(button::LEARN);
	instrumentClipView.modEncoderButtonAction(1, true);
	instrumentClipView.modEncoderButtonAction(1, false);
	release(button::LEARN);
	release(button::SHIFT);
	const AutoParam* lpf = editor.other(params::Kind::PATCHED, params::LOCAL_LPF_FREQ);
	int32_t last_node = -1;
	for (int32_t i = 0; i < lpf->nodeCount(); ++i) {
		last_node = std::max(last_node, lpf->nodeAt(i)->pos);
	}
	const std::array<int32_t, kDisplayWidth> after = editor.steps();
	const std::string popup = firmware_host::popupTextShown();
	// The clip view's copy outlives the clip it came from, until the next copy.
	if (instrumentClipView.copiedParamAutomation.nodes != nullptr) {
		delugeDealloc(instrumentClipView.copiedParamAutomation.nodes);
		instrumentClipView.copiedParamAutomation = {};
	}

	CHECK(in_clip_view);
	CHECK(copied);
	LONGS_EQUAL(192, page_start);
	CHECK(last_node < 180);
	CHECK(before == after);
	STRCMP_EQUAL("Can't paste automation", popup.c_str());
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
// Playback on the internal clock, as pressing play starts it, for as long as this lives: one clip alone, the synth's
// unless said otherwise, or the arrangement, for the song's parameters, and no MIDI clock sent.
class Playback {
public:
	explicit Playback(Instruments& world) : Playback(world, world.synth_clip) {}
	// For nullptr, the arrangement, which plays the song's parameters.
	Playback(Instruments& world, Clip* clip)
	    : world_(world), clip_(clip), midi_clock_(playbackHandler.midiOutClockEnabled) {
		for (int32_t i = 0; i < world.song->sessionClips.getNumElements(); ++i) {
			Clip* other = world.song->sessionClips.getClipAtIndex(i);
			other->activeIfNoSolo = other == clip;
		}
		playbackHandler.midiOutClockEnabled = false;
		// The value playing, not one at a position edited in the clip view (View::setModRegion()).
		view.setModRegion();
		playbackHandler.setupPlaybackUsingInternalClock();
	}
	~Playback() {
		stop();
		playbackHandler.midiOutClockEnabled = midi_clock_;
		uiTimerManager.unsetTimer(TimerName::DISPLAY_AUTOMATION);
	}
	Playback(const Playback&) = delete;
	Playback& operator=(const Playback&) = delete;
	Playback(Playback&&) = delete;
	Playback& operator=(Playback&&) = delete;

	// Plays on for some samples, as the audio engine does: each tick actioned as it falls due
	// (AudioEngine::tickSongFinalizeWindows(), which the tests don't build), and the automation interpolated through
	// each render window between them, as the render does (tickSamples()).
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
			tickSamples(static_cast<int32_t>(window));
			AudioEngine::audioSampleTimer += window;
		}
	}
	// The play button pressed again: playback ends (PlaybackHandler::endPlayback()).
	void stop() {
		if (!stopped_) {
			playbackHandler.endPlayback();
			stopped_ = true;
		}
	}
	// What the UI timer does if it's due, as it is once a parameter of the knobs' has changed: it shows the value in
	// the automation editor, and is done (UITimerManager::routine(), TimerName::DISPLAY_AUTOMATION). Whether it was.
	static bool runAutomationTimer() {
		view.handleParamAutomationNotice();
		if (!uiTimerManager.isTimerSet(TimerName::DISPLAY_AUTOMATION)) {
			return false;
		}
		uiTimerManager.unsetTimer(TimerName::DISPLAY_AUTOMATION);
		automationView.displayAutomation();
		return true;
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
	// A window's automation interpolated, as the output's render does: a synth's (SoundInstrument::renderOutput()), a
	// kit's or an audio output's (GlobalEffectableForClip::renderOutput()), with each of a kit's sound drums' rows
	// (Kit::renderGlobalEffectableForClip()), or the song's, in the arrangement (Song::renderAudio()). A MIDI or CV
	// clip's automation moves only on its ticks (Clip::processCurrentPos()).
	void tickSamples(int32_t window) {
		std::array<char, MODEL_STACK_MAX_SIZE> memory{};
		ModelStack* stack = setupModelStackWithSong(memory.data(), world_.song);
		if (clip_ == nullptr) {
			world_.song->paramManager.tickSamples(window, world_.song->addToModelStack(stack));
			return;
		}
		if (clip_->output->type == OutputType::MIDI_OUT || clip_->output->type == OutputType::CV) {
			return;
		}
		ModelStackWithTimelineCounter* timeline_stack = stack->addTimelineCounter(clip_);
		clip_->paramManager.tickSamples(window, timeline_stack->addOtherTwoThingsButNoNoteRow(
		                                            clip_->output->toModControllable(), &clip_->paramManager));
		if (clip_->output->type != OutputType::KIT) {
			return;
		}
		auto& rows = static_cast<InstrumentClip*>(clip_)->noteRows;
		for (int32_t i = 0; i < rows.getNumElements(); ++i) {
			NoteRow* row = rows.getElement(i);
			if (row->drum != nullptr && row->drum->type == DrumType::SOUND) {
				row->paramManager.tickSamples(window, timeline_stack->addNoteRow(i, row)->addOtherTwoThings(
				                                          static_cast<SoundDrum*>(row->drum), &row->paramManager));
			}
		}
	}

	// The samples the device renders at a time.
	static constexpr uint32_t kRenderWindow = 128;
	Instruments& world_;
	Clip* clip_;
	bool midi_clock_;
	bool stopped_ = false;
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

// Playback stopped on a step whose value hasn't changed since the UI timer last showed it: the editor shows the clip
// value again, on the display and the gold knobs' indicators, as when playback hasn't begun, not the value last played
// (issue #5460). Nothing playing changes a parameter there, so the UI timer isn't due to show it.
TEST(AutomationViewTests, StoppingPlaybackShowsTheClipValueAgain) {
	Instruments world;
	ParamEditor editor(world, world.synth_clip, params::Kind::PATCHED, params::LOCAL_LPF_FREQ);
	const int32_t clip_value = editor.now();
	for (int32_t x = 0; x < kDisplayWidth; ++x) {
		tap(x, 0);
	}
	int32_t played = -1;
	bool shown_while_playing = false;
	bool due_after_stopping = true;
	std::string stopped;
	{
		Playback playback(world);
		playback.play(1);
		playback.play((5 * kSamplesPerStep) + (kSamplesPerStep / 2));
		played = editor.now();
		shown_while_playing = Playback::runAutomationTimer();
		playback.stop();
		due_after_stopping = Playback::runAutomationTimer();
		stopped = misrendered({}, {});
	}

	CHECK(clip_value != 0);
	LONGS_EQUAL(0, played);
	CHECK(shown_while_playing);
	CHECK(!due_after_stopping);
	STRCMP_EQUAL("", stopped.c_str());
}

// Playback started on a step whose value the sound already has, e.g. as the last stop left it: the editor shows the
// value playing, as anywhere else, though nothing playing changes a parameter there to make the UI timer due.
TEST(AutomationViewTests, StartingPlaybackShowsTheValuePlaying) {
	Instruments world;
	ParamEditor editor(world, world.synth_clip, params::Kind::PATCHED, params::LOCAL_LPF_FREQ);
	const int32_t clip_value = editor.now();
	for (int32_t x = 0; x < kDisplayWidth; ++x) {
		tap(x, 0);
	}
	{
		Playback playback(world);
		playback.play(1);
		playback.play(kSamplesPerStep / 2);
		Playback::runAutomationTimer();
	}
	Playback::runAutomationTimer();
	const std::string stopped = misrendered({}, {});
	int32_t played = -1;
	std::string playing;
	{
		Playback playback(world);
		playback.play(1);
		playback.play(kSamplesPerStep / 2);
		played = editor.now();
		Playback::runAutomationTimer();
		playing = misrendered({}, {});
	}

	CHECK(clip_value != 0);
	STRCMP_EQUAL("", stopped.c_str());
	LONGS_EQUAL(0, played);
	STRCMP_EQUAL("", playing.c_str());
}

namespace {
// A clip in the clip view, 96 ticks long and a step a pad, whose first gold knob's parameter a note as long as the
// clip, held, automates over the whole clip, 20 knob positions above its clip value, as the UI routine then shows.
class WholeClipAutomationInTheClipView {
public:
	WholeClipAutomationInTheClipView(Instruments& world, InstrumentClip* clip) : world_(world) {
		clip->loopLength = 96;
		clip->yScroll = 0;
		world.song->xZoom[NAVIGATION_CLIP] = 12;
		world.song->xScroll[NAVIGATION_CLIP] = 0;
		world.song->setCurrentClip(clip);
		deluge::gui::setRootUILowLevel(&instrumentClipView);
		view.setActiveModControllableTimelineCounter(clip);
		instrumentClipView.padAction(0, 5, 127);
		AudioEngine::audioSampleTimer += kEditPadHoldTime + 1;
		instrumentClipView.padAction(0, 5, 0);
		NoteRow* row = clip->getNoteRowOnScreen(5, world.song);
		CHECK(row != nullptr && row->notes.getNumElements() == 1);
		row->notes.getElement(0)->setLength(96);
		instrumentClipView.padAction(0, 5, 127);
		AudioEngine::audioSampleTimer += kEditPadHoldTime + 1;
		instrumentClipView.modEncoderAction(0, 20);
		instrumentClipView.padAction(0, 5, 0);
		showIndicators();
	}
	~WholeClipAutomationInTheClipView() {
		view.setActiveModControllableTimelineCounter(nullptr);
		world_.song->setCurrentClip(nullptr);
		firmware_host::showNoUI();
	}
	WholeClipAutomationInTheClipView(const WholeClipAutomationInTheClipView&) = delete;
	WholeClipAutomationInTheClipView& operator=(const WholeClipAutomationInTheClipView&) = delete;
	WholeClipAutomationInTheClipView(WholeClipAutomationInTheClipView&&) = delete;
	WholeClipAutomationInTheClipView& operator=(WholeClipAutomationInTheClipView&&) = delete;

	// The first gold knob's indicator level for its parameter's clip value, and for its automation.
	[[nodiscard]] static int32_t clipLevel() {
		ModelStackWithAutoParam* lane = knob();
		return level(lane, lane->autoParam->getClipValue());
	}
	[[nodiscard]] static int32_t automationLevel() {
		ModelStackWithAutoParam* lane = knob();
		CHECK(lane->autoParam->isAutomated());
		return level(lane, lane->autoParam->getValuePossiblyAtPos(0, lane));
	}
	[[nodiscard]] static int32_t indicator() { return indicator_leds::knobIndicatorLevels[0]; }
	// What the UI timer does if it's due, as it is once a parameter of the knobs' has changed: it shows the gold knobs'
	// values (UITimerManager::routine(), TimerName::DISPLAY_AUTOMATION, View::displayAutomation()).
	static void showIndicators() {
		view.handleParamAutomationNotice();
		if (uiTimerManager.isTimerSet(TimerName::DISPLAY_AUTOMATION)) {
			uiTimerManager.unsetTimer(TimerName::DISPLAY_AUTOMATION);
			view.displayAutomation();
		}
	}

private:
	static ModelStackWithAutoParam* knob() {
		return view.activeModControllableModelStack.modControllable->getParamFromModEncoder(
		    0, &view.activeModControllableModelStack, false);
	}
	static int32_t level(ModelStackWithAutoParam* lane, int32_t value) {
		return lane->paramCollection->paramValueToKnobPos(value, lane) + kKnobPosOffset;
	}
	Instruments& world_;
};

// A MIDI clip whose first gold knob sends CC 74.
InstrumentClip* midiClipWithAKnob(Instruments& world) {
	InstrumentClip* clip = world.addMidiClip();
	auto* midi = static_cast<MIDIInstrument*>(clip->output);
	*midi->getModKnobMode() = 0;
	midi->modKnobCCAssignments.at(0) = 74;
	return clip;
}

// Playback in the clip view, its gold knobs' indicators shown while it plays, as anything showing them again does,
// then stopped: the first's level while playing and once stopped.
std::array<int32_t, 2> playedThenStopped(Instruments& world, Clip* clip) {
	std::array<int32_t, 2> levels{};
	Playback playback(world, clip);
	playback.play(1);
	playback.play(kSamplesPerStep);
	view.setKnobIndicatorLevels();
	levels[0] = WholeClipAutomationInTheClipView::indicator();
	playback.stop();
	WholeClipAutomationInTheClipView::showIndicators();
	levels[1] = WholeClipAutomationInTheClipView::indicator();
	return levels;
}
} // namespace

// Playback stopped in the clip view: the gold knobs' indicators show the clip value again, as the automation editor's
// do (StoppingPlaybackShowsTheClipValueAgain), not the value last played. Here a synth's delay, which a held note's
// knob automated over the whole clip. Nothing showed the indicators again when playback ended, so they kept the value
// last shown, until something else changed one of the knobs' parameters.
TEST(AutomationViewTests, StoppingPlaybackInTheClipViewShowsTheClipValueAgain) {
	Instruments world;
	*world.synth->getModKnobMode() = 3;
	WholeClipAutomationInTheClipView clip_view(world, world.synth_clip);
	const std::array<int32_t, 2> levels = playedThenStopped(world, world.synth_clip);

	CHECK(WholeClipAutomationInTheClipView::clipLevel() != WholeClipAutomationInTheClipView::automationLevel());
	LONGS_EQUAL(WholeClipAutomationInTheClipView::automationLevel(), levels[0]);
	LONGS_EQUAL(WholeClipAutomationInTheClipView::clipLevel(), levels[1]);
}

// The same for a MIDI clip's CC.
TEST(AutomationViewTests, StoppingPlaybackInAMidiClipsViewShowsTheClipValueAgain) {
	Instruments world;
	InstrumentClip* clip = midiClipWithAKnob(world);
	WholeClipAutomationInTheClipView clip_view(world, clip);
	const std::array<int32_t, 2> levels = playedThenStopped(world, clip);

	CHECK(WholeClipAutomationInTheClipView::clipLevel() != WholeClipAutomationInTheClipView::automationLevel());
	LONGS_EQUAL(WholeClipAutomationInTheClipView::automationLevel(), levels[0]);
	LONGS_EQUAL(WholeClipAutomationInTheClipView::clipLevel(), levels[1]);
}

// Playback started in the clip view on automation covering the whole clip: the gold knobs' indicators show the value
// playing, as the automation editor's do (StartingPlaybackShowsTheValuePlaying), though the value never changes as it
// plays. Stopped, they showed the clip value, and nothing showed them again when playback began.
TEST(AutomationViewTests, StartingPlaybackInTheClipViewShowsTheValuePlaying) {
	Instruments world;
	*world.synth->getModKnobMode() = 3;
	WholeClipAutomationInTheClipView clip_view(world, world.synth_clip);
	const int32_t stopped = WholeClipAutomationInTheClipView::indicator();
	int32_t playing = -1;
	{
		Playback playback(world);
		playback.play(1);
		WholeClipAutomationInTheClipView::showIndicators();
		playing = WholeClipAutomationInTheClipView::indicator();
	}

	CHECK(WholeClipAutomationInTheClipView::clipLevel() != WholeClipAutomationInTheClipView::automationLevel());
	LONGS_EQUAL(WholeClipAutomationInTheClipView::clipLevel(), stopped);
	LONGS_EQUAL(WholeClipAutomationInTheClipView::automationLevel(), playing);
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

// Entering automation on the grid during playback --------------------------------------------------------------

namespace {
// A lane of the grid: a clip's parameter, or for no clip, the song's, in the arrangement's editor.
struct GridLane {
	Clip* clip;
	params::Kind kind;
	int32_t id;
	// What the display names it.
	const char* name;
};

// The knob position a pad's row enters: a route's rows run from -128 to 128 (ARoutesPadsRunFromMinusFiftyToFifty), and
// the top row of a MIDI CC enters 127 (AMidiClipsCCRunsToOneHundredAndTwentySeven). So does an expression's Y or Z,
// on any clip, matching a MIDI CC's range: its top row stores the maximum, which reads back as 127
// (ExpressionParamSet::paramValueToKnobPos()).
int32_t rowValue(params::Kind kind, int32_t id, int32_t y) {
	if (kind == params::Kind::PATCH_CABLE) {
		return kRouteRowValues.at(y);
	}
	const bool to_127 =
	    kind == params::Kind::MIDI || (kind == params::Kind::EXPRESSION && id != Expression::X_PITCH_BEND);
	return to_127 && y == kDisplayHeight - 1 ? 127 : kRowValues.at(y);
}

// The row pressed in each step as playback reaches it: every row, each step a different one from the last.
constexpr std::array<int32_t, kDisplayWidth> kEntryRows{0, 3, 6, 1, 4, 7, 2, 5, 0, 3, 6, 1, 4, 7, 2, 5};

// Each step of a clip, a step 12 ticks wide, at the value expected at its start; and without interpolation, held to its
// end. With interpolation, a step's middle lies between its value and the next step's.
void checkSteps(const ParamEditor& editor, const std::array<int32_t, kDisplayWidth>& expected, int32_t length,
                bool interpolate, const char* when) {
	for (int32_t x = 0; x < kDisplayWidth && x * 12 < length; ++x) {
		const std::string where = std::string(when) + ", step " + std::to_string(x);
		LONGS_EQUAL_TEXT(expected.at(x), editor.at(x * 12), where.c_str());
		if (!interpolate) {
			LONGS_EQUAL_TEXT(expected.at(x), editor.at((x * 12) + 11), where.c_str());
		}
		else if ((x + 1) * 12 < length) {
			const int32_t middle = editor.at((x * 12) + 6);
			CHECK_TEXT(middle >= std::min(expected.at(x), expected.at(x + 1)), where.c_str());
			CHECK_TEXT(middle <= std::max(expected.at(x), expected.at(x + 1)), where.c_str());
		}
	}
}

// What the grid, the gold knobs' indicators and the display show as playback goes on, once the UI timer has shown
// the value playing, the display naming the parameter.
void checkShown(Playback& playback, const GridLane& lane, const char* when) {
	playback.play(kSamplesPerTick);
	Playback::showAutomation();
	STRCMP_EQUAL_TEXT("", (misrendered({}, {}) + nameMisrendered(lane.name)).c_str(), when);
}

using Steps = std::array<int32_t, kDisplayWidth>;

// A pad pressed in each step as playback reaches it, giving the values entered.
Steps enterEachStep(Playback& playback, const ParamEditor& editor, const GridLane& lane, bool interpolate) {
	Steps entered{};
	for (int32_t x = 0; x < kDisplayWidth; ++x) {
		if (x > 0) {
			playback.play(kSamplesPerStep);
		}
		tap(x, kEntryRows.at(x));
		entered.at(x) = rowValue(lane.kind, lane.id, kEntryRows.at(x));
	}
	CHECK(editor.automated());
	checkSteps(editor, entered, 192, interpolate, "entered");
	checkShown(playback, lane, "entered");
	return entered;
}

// Rotated a step to the right, the last step wrapping round to the first, giving the steps' values.
Steps rotateAStep(Playback& playback, const ParamEditor& editor, const GridLane& lane, bool interpolate,
                  const Steps& entered) {
	press(button::Y_ENC);
	automationView.horizontalEncoderAction(1);
	release(button::Y_ENC);
	Steps rotated{};
	for (int32_t x = 0; x < kDisplayWidth; ++x) {
		rotated.at(x) = entered.at((x + kDisplayWidth - 1) % kDisplayWidth);
	}
	checkSteps(editor, rotated, 192, interpolate, "rotated");
	checkShown(playback, lane, "rotated");
	return rotated;
}

// Shortened a step: the grid greys the step past the clip's end.
void shortenAStep(Playback& playback, const ParamEditor& editor, const GridLane& lane, bool interpolate,
                  const Steps& rotated) {
	press(button::SHIFT);
	automationView.horizontalEncoderAction(-1);
	release(button::SHIFT);
	finishAnimations();
	LONGS_EQUAL(180, lane.clip->loopLength);
	checkSteps(editor, rotated, lane.clip->loopLength, interpolate, "shortened");
	checkShown(playback, lane, "shortened");
}

// Zoomed in, to 6 ticks a pad: a pad pressed sets half of what was a step, leaving its first half.
void zoomInAndEdit(Playback& playback, const ParamEditor& editor, const GridLane& lane, bool interpolate,
                   const Steps& rotated) {
	zoom(1);
	LONGS_EQUAL(6, currentSong->xZoom[automationView.navSysId]);
	tap(3, 7);
	LONGS_EQUAL_TEXT(rowValue(lane.kind, lane.id, 7), editor.at(18), "zoomed in");
	LONGS_EQUAL_TEXT(rotated.at(1), editor.at(12), "zoomed in");
	if (!interpolate) {
		LONGS_EQUAL_TEXT(rowValue(lane.kind, lane.id, 7), editor.at(23), "zoomed in");
	}
	LONGS_EQUAL_TEXT(rotated.at(2), editor.at(24), "zoomed in");
	checkShown(playback, lane, "zoomed in");
}

// Scrolled a page, to tick 96: two pads pressed, leaving the steps between.
void scrollAndEdit(Playback& playback, const ParamEditor& editor, const GridLane& lane, const Steps& rotated) {
	scroll(1);
	LONGS_EQUAL(96, currentSong->xScroll[automationView.navSysId]);
	tap(2, 1);
	tap(9, 6);
	LONGS_EQUAL_TEXT(rowValue(lane.kind, lane.id, 1), editor.at(108), "scrolled");
	LONGS_EQUAL_TEXT(rowValue(lane.kind, lane.id, 6), editor.at(150), "scrolled");
	LONGS_EQUAL_TEXT(rotated.at(8), editor.at(96), "scrolled");
	LONGS_EQUAL_TEXT(rotated.at(10), editor.at(120), "scrolled");
	checkShown(playback, lane, "scrolled");
}

// The pads of a ramp from the page's fifth pad to its twelfth, each rising from the last: smoothly with interpolation,
// and without, each pad but the last holding its value.
void checkRampsPads(const ParamEditor& editor, bool interpolate) {
	for (int32_t pad = 5; pad <= 11; ++pad) {
		const std::string where = "ramp, pad " + std::to_string(pad);
		const int32_t start = 96 + (pad * 6);
		CHECK_TEXT(editor.at(start) > editor.at(start - 6), where.c_str());
		if (interpolate) {
			CHECK_TEXT(editor.at(start + 3) > editor.at(start), where.c_str());
		}
		else if (pad < 11) {
			LONGS_EQUAL_TEXT(editor.at(start), editor.at(start + 3), where.c_str());
		}
	}
}

// A long press from the page's fifth pad, at tick 120, to its twelfth, ending at tick 167, ramps from the bottom row's
// value at the first's start to the top's at the last's last node: smoothly with interpolation, and without, in steps a
// pad wide between them, each end pad holding its own value for a node.
void enterARamp(Playback& playback, const ParamEditor& editor, const GridLane& lane, bool interpolate) {
	automationView.padAction(4, 0, 127);
	automationView.padAction(11, 7, 127);
	STRCMP_EQUAL_TEXT("", (misrendered({4, 11}, {}) + nameMisrendered(lane.name)).c_str(), "ramp held");
	automationView.padAction(11, 7, 0);
	automationView.padAction(4, 0, 0);
	LONGS_EQUAL_TEXT(rowValue(lane.kind, lane.id, 0), editor.at(120), "ramp");
	LONGS_EQUAL_TEXT(rowValue(lane.kind, lane.id, 7), editor.at(165), "ramp");
	if (!interpolate) {
		LONGS_EQUAL_TEXT(rowValue(lane.kind, lane.id, 0), editor.at(122), "ramp");
	}
	checkRampsPads(editor, interpolate);
	checkShown(playback, lane, "ramp");
}

// Automation entered on the grid during playback, as a user would: interpolation turned on or off with its shortcut,
// then a pad pressed in each step as playback reaches it, the automation rotated a step, the clip shortened a step, the
// grid zoomed in and a pad pressed, scrolled a page and two pressed, and a ramp entered with a long press. After each,
// the steps hold what was entered, and the grid, the gold knobs' indicators and the display show it. The arrangement
// has no clip to shorten.
void enterAutomationDuringPlayback(Instruments& world, const ParamEditor& editor, const GridLane& lane,
                                   bool interpolate) {
	if (automationView.interpolation != interpolate) {
		press(button::SHIFT);
		tap(0, kInterpolationPadY);
		release(button::SHIFT);
	}
	CHECK_EQUAL(interpolate, automationView.interpolation);
	Playback playback(world, lane.clip);
	playback.play(1);
	CHECK(playbackHandler.isEitherClockActive());
	CHECK(currentPlaybackMode == (lane.clip == nullptr ? static_cast<PlaybackMode*>(&arrangement) : &session));

	const Steps entered = enterEachStep(playback, editor, lane, interpolate);
	const Steps rotated = rotateAStep(playback, editor, lane, interpolate, entered);
	if (lane.clip != nullptr) {
		shortenAStep(playback, editor, lane, interpolate, rotated);
	}
	zoomInAndEdit(playback, editor, lane, interpolate, rotated);
	scrollAndEdit(playback, editor, lane, rotated);
	enterARamp(playback, editor, lane, interpolate);
}

// The first global LFO's route to the synth's pan given depth, as a user would: chosen in the editor with playback
// stopped, and its gold knob turned up.
void turnUpLfoToPan(Instruments& world) {
	ParamEditor route(world, world.synth_clip, params::Kind::PATCH_CABLE, lfoToPan());
	for (int32_t i = 0; i < 32; ++i) {
		automationView.modEncoderAction(0, 1);
	}
	CHECK_FALSE(route.automated());
	CHECK(route.at(0) > 0);
}

// The clip's parameter shown in its editor, entered during playback.
void enterClipAutomation(Instruments& world, Clip* clip, params::Kind kind, int32_t id, const char* name,
                         bool interpolate) {
	const ParamEditor editor(world, clip, kind, id);
	enterAutomationDuringPlayback(world, editor, {.clip = clip, .kind = kind, .id = id, .name = name}, interpolate);
}
// The song's parameter shown in the arrangement's editor, entered as the arrangement plays.
void enterSongAutomation(Instruments& world, params::Kind kind, int32_t id, const char* name, bool interpolate) {
	const ParamEditor editor(world, kind, id);
	enterAutomationDuringPlayback(world, editor, {.clip = nullptr, .kind = kind, .id = id, .name = name}, interpolate);
}
} // namespace

TEST(AutomationViewTests, ASynthsFilterEnteredDuringPlaybackWithInterpolation) {
	Instruments world;
	enterClipAutomation(world, world.synth_clip, params::Kind::PATCHED, params::LOCAL_LPF_FREQ, "LPF frequency", true);
}
TEST(AutomationViewTests, ASynthsFilterEnteredDuringPlaybackWithoutInterpolation) {
	Instruments world;
	enterClipAutomation(world, world.synth_clip, params::Kind::PATCHED, params::LOCAL_LPF_FREQ, "LPF frequency", false);
}
TEST(AutomationViewTests, AMidiClipsCCEnteredDuringPlaybackWithInterpolation) {
	Instruments world;
	enterClipAutomation(world, world.addMidiClip(), params::Kind::MIDI, 74, "CC 74", true);
}
TEST(AutomationViewTests, AMidiClipsCCEnteredDuringPlaybackWithoutInterpolation) {
	Instruments world;
	enterClipAutomation(world, world.addMidiClip(), params::Kind::MIDI, 74, "CC 74", false);
}
TEST(AutomationViewTests, AMidiClipsArpGateEnteredDuringPlaybackWithInterpolation) {
	Instruments world;
	enterClipAutomation(world, world.addMidiClip(), params::Kind::UNPATCHED_GLOBAL, params::UNPATCHED_ARP_GATE,
	                    "Arp gate", true);
}
TEST(AutomationViewTests, ACvClipsArpGateEnteredDuringPlaybackWithoutInterpolation) {
	Instruments world;
	enterClipAutomation(world, world.addCvClip(), params::Kind::UNPATCHED_GLOBAL, params::UNPATCHED_ARP_GATE,
	                    "Arp gate", false);
}
TEST(AutomationViewTests, ASynthsPitchBendEnteredDuringPlaybackWithInterpolation) {
	Instruments world;
	enterClipAutomation(world, world.synth_clip, params::Kind::EXPRESSION, Expression::X_PITCH_BEND, "Pitch bend",
	                    true);
}
TEST(AutomationViewTests, ASynthsPitchBendEnteredDuringPlaybackWithoutInterpolation) {
	Instruments world;
	enterClipAutomation(world, world.synth_clip, params::Kind::EXPRESSION, Expression::X_PITCH_BEND, "Pitch bend",
	                    false);
}
TEST(AutomationViewTests, ASynthsTimbreEnteredDuringPlaybackWithInterpolation) {
	Instruments world;
	enterClipAutomation(world, world.synth_clip, params::Kind::EXPRESSION, Expression::Y_SLIDE_TIMBRE, "Mod wheel",
	                    true);
}
TEST(AutomationViewTests, ASynthsTimbreEnteredDuringPlaybackWithoutInterpolation) {
	Instruments world;
	enterClipAutomation(world, world.synth_clip, params::Kind::EXPRESSION, Expression::Y_SLIDE_TIMBRE, "Mod wheel",
	                    false);
}
TEST(AutomationViewTests, ASynthsPressureEnteredDuringPlaybackWithInterpolation) {
	Instruments world;
	enterClipAutomation(world, world.synth_clip, params::Kind::EXPRESSION, Expression::Z_PRESSURE, "Channel pressure",
	                    true);
}
TEST(AutomationViewTests, ASynthsPressureEnteredDuringPlaybackWithoutInterpolation) {
	Instruments world;
	enterClipAutomation(world, world.synth_clip, params::Kind::EXPRESSION, Expression::Z_PRESSURE, "Channel pressure",
	                    false);
}
TEST(AutomationViewTests, AMidiClipsPitchBendEnteredDuringPlaybackWithInterpolation) {
	Instruments world;
	enterClipAutomation(world, world.addMidiClip(), params::Kind::MIDI, CC_NUMBER_PITCH_BEND, "Pitch bend", true);
}
TEST(AutomationViewTests, AMidiClipsPitchBendEnteredDuringPlaybackWithoutInterpolation) {
	Instruments world;
	enterClipAutomation(world, world.addMidiClip(), params::Kind::MIDI, CC_NUMBER_PITCH_BEND, "Pitch bend", false);
}
TEST(AutomationViewTests, AMidiClipsTimbreEnteredDuringPlaybackWithInterpolation) {
	Instruments world;
	enterClipAutomation(world, world.addMidiClip(), params::Kind::MIDI, CC_NUMBER_Y_AXIS, "Mod wheel", true);
}
TEST(AutomationViewTests, AMidiClipsTimbreEnteredDuringPlaybackWithoutInterpolation) {
	Instruments world;
	enterClipAutomation(world, world.addMidiClip(), params::Kind::MIDI, CC_NUMBER_Y_AXIS, "Mod wheel", false);
}
TEST(AutomationViewTests, AMidiClipsPressureEnteredDuringPlaybackWithInterpolation) {
	Instruments world;
	enterClipAutomation(world, world.addMidiClip(), params::Kind::MIDI, CC_NUMBER_AFTERTOUCH, "Channel pressure", true);
}
TEST(AutomationViewTests, AMidiClipsPressureEnteredDuringPlaybackWithoutInterpolation) {
	Instruments world;
	enterClipAutomation(world, world.addMidiClip(), params::Kind::MIDI, CC_NUMBER_AFTERTOUCH, "Channel pressure",
	                    false);
}
TEST(AutomationViewTests, ACvClipsPitchBendEnteredDuringPlaybackWithInterpolation) {
	Instruments world;
	enterClipAutomation(world, world.addCvClip(), params::Kind::EXPRESSION, Expression::X_PITCH_BEND, "Pitch bend",
	                    true);
}
TEST(AutomationViewTests, ACvClipsPitchBendEnteredDuringPlaybackWithoutInterpolation) {
	Instruments world;
	enterClipAutomation(world, world.addCvClip(), params::Kind::EXPRESSION, Expression::X_PITCH_BEND, "Pitch bend",
	                    false);
}
TEST(AutomationViewTests, ACvClipsTimbreEnteredDuringPlaybackWithInterpolation) {
	Instruments world;
	enterClipAutomation(world, world.addCvClip(), params::Kind::EXPRESSION, Expression::Y_SLIDE_TIMBRE, "Mod wheel",
	                    true);
}
TEST(AutomationViewTests, ACvClipsTimbreEnteredDuringPlaybackWithoutInterpolation) {
	Instruments world;
	enterClipAutomation(world, world.addCvClip(), params::Kind::EXPRESSION, Expression::Y_SLIDE_TIMBRE, "Mod wheel",
	                    false);
}
TEST(AutomationViewTests, ACvClipsPressureEnteredDuringPlaybackWithInterpolation) {
	Instruments world;
	enterClipAutomation(world, world.addCvClip(), params::Kind::EXPRESSION, Expression::Z_PRESSURE, "Channel pressure",
	                    true);
}
TEST(AutomationViewTests, ACvClipsPressureEnteredDuringPlaybackWithoutInterpolation) {
	Instruments world;
	enterClipAutomation(world, world.addCvClip(), params::Kind::EXPRESSION, Expression::Z_PRESSURE, "Channel pressure",
	                    false);
}
TEST(AutomationViewTests, ASynthsRouteEnteredDuringPlaybackWithInterpolation) {
	Instruments world;
	enterClipAutomation(world, world.synth_clip, params::Kind::PATCH_CABLE, lfoToPan(), "lfo1 -> Pan", true);
}
TEST(AutomationViewTests, ASynthsRouteEnteredDuringPlaybackWithoutInterpolation) {
	Instruments world;
	enterClipAutomation(world, world.synth_clip, params::Kind::PATCH_CABLE, lfoToPan(), "lfo1 -> Pan", false);
}
TEST(AutomationViewTests, AKitRowsRouteEnteredDuringPlaybackWithInterpolation) {
	Instruments world;
	world.kit->selectedDrum = world.drum;
	world.kit_clip->affectEntire = false;
	enterClipAutomation(world, world.kit_clip, params::Kind::PATCH_CABLE, velocityToVolume(), "velo -> Level", true);
}
TEST(AutomationViewTests, AKitRowsRouteEnteredDuringPlaybackWithoutInterpolation) {
	Instruments world;
	world.kit->selectedDrum = world.drum;
	world.kit_clip->affectEntire = false;
	enterClipAutomation(world, world.kit_clip, params::Kind::PATCH_CABLE, velocityToVolume(), "velo -> Level", false);
}
TEST(AutomationViewTests, ASynthsDepthRouteEnteredDuringPlaybackWithInterpolation) {
	Instruments world;
	turnUpLfoToPan(world);
	enterClipAutomation(world, world.synth_clip, params::Kind::PATCH_CABLE, envelopeToLfoToPan(), "env2 -> lfo1 -> Pan",
	                    true);
}
TEST(AutomationViewTests, ASynthsDepthRouteEnteredDuringPlaybackWithoutInterpolation) {
	Instruments world;
	turnUpLfoToPan(world);
	enterClipAutomation(world, world.synth_clip, params::Kind::PATCH_CABLE, envelopeToLfoToPan(), "env2 -> lfo1 -> Pan",
	                    false);
}
TEST(AutomationViewTests, AKitRowsDepthRouteEnteredDuringPlaybackWithInterpolation) {
	Instruments world;
	world.kit->selectedDrum = world.drum;
	world.kit_clip->affectEntire = false;
	enterClipAutomation(world, world.kit_clip, params::Kind::PATCH_CABLE, lfoToVelocityToVolume(),
	                    "lfo1 -> velo -> Level", true);
}
TEST(AutomationViewTests, AKitRowsDepthRouteEnteredDuringPlaybackWithoutInterpolation) {
	Instruments world;
	world.kit->selectedDrum = world.drum;
	world.kit_clip->affectEntire = false;
	enterClipAutomation(world, world.kit_clip, params::Kind::PATCH_CABLE, lfoToVelocityToVolume(),
	                    "lfo1 -> velo -> Level", false);
}
TEST(AutomationViewTests, TheSongsFilterEnteredAsTheArrangementPlaysWithInterpolation) {
	Instruments world;
	enterSongAutomation(world, params::Kind::UNPATCHED_GLOBAL, params::UNPATCHED_LPF_FREQ, "LPF frequency", true);
}
TEST(AutomationViewTests, TheSongsFilterEnteredAsTheArrangementPlaysWithoutInterpolation) {
	Instruments world;
	enterSongAutomation(world, params::Kind::UNPATCHED_GLOBAL, params::UNPATCHED_LPF_FREQ, "LPF frequency", false);
}
TEST(AutomationViewTests, AnAudioClipsFilterEnteredDuringPlaybackWithInterpolation) {
	Instruments world;
	enterClipAutomation(world, world.audio_clip, params::Kind::UNPATCHED_GLOBAL, params::UNPATCHED_LPF_FREQ,
	                    "LPF frequency", true);
}
TEST(AutomationViewTests, AnAudioClipsFilterEnteredDuringPlaybackWithoutInterpolation) {
	Instruments world;
	enterClipAutomation(world, world.audio_clip, params::Kind::UNPATCHED_GLOBAL, params::UNPATCHED_LPF_FREQ,
	                    "LPF frequency", false);
}
TEST(AutomationViewTests, AKitsFilterEnteredDuringPlaybackWithInterpolation) {
	Instruments world;
	world.kit_clip->affectEntire = true;
	enterClipAutomation(world, world.kit_clip, params::Kind::UNPATCHED_GLOBAL, params::UNPATCHED_LPF_FREQ,
	                    "LPF frequency", true);
	world.kit_clip->affectEntire = false;
}
TEST(AutomationViewTests, AKitsFilterEnteredDuringPlaybackWithoutInterpolation) {
	Instruments world;
	world.kit_clip->affectEntire = true;
	enterClipAutomation(world, world.kit_clip, params::Kind::UNPATCHED_GLOBAL, params::UNPATCHED_LPF_FREQ,
	                    "LPF frequency", false);
	world.kit_clip->affectEntire = false;
}

// In pad selection mode, an undo of a selected pad's gold knob turn shows the pad's value as it was again, on the
// display and the gold knobs' indicators, as does its redo; and so for two pads selected, each knob's indicator
// showing one's value.
TEST(AutomationViewTests, UndoInPadSelectionModeShowsTheSelectedPadsValue) {
	Instruments world;
	ParamEditor editor(world, world.synth_clip, params::Kind::PATCHED, params::LOCAL_LPF_FREQ);
	press(button::SHIFT);
	tap(0, kPadSelectionPadY);
	release(button::SHIFT);
	tap(5, 0);
	const int32_t before = editor.at(60);
	automationView.modEncoderAction(0, 7);
	undo();
	const int32_t undone = editor.at(60);
	const std::string undone_shown = misrendered({5}, {5});
	redo();
	const int32_t redone = editor.at(60);
	const std::string redone_shown = misrendered({5}, {5});
	automationView.padAction(2, 0, 127);
	automationView.padAction(9, 0, 127);
	automationView.padAction(9, 0, 0);
	automationView.padAction(2, 0, 0);
	const int32_t two_before = editor.at(24);
	automationView.modEncoderAction(0, 6);
	undo();
	const int32_t two_undone = editor.at(24);
	const std::string two_undone_shown = misrendered({2, 9}, {2, 9});
	redo();

	LONGS_EQUAL(before, undone);
	STRCMP_EQUAL("", undone_shown.c_str());
	LONGS_EQUAL(before + 7, redone);
	STRCMP_EQUAL("", redone_shown.c_str());
	LONGS_EQUAL(two_before, two_undone);
	STRCMP_EQUAL("", two_undone_shown.c_str());
	LONGS_EQUAL(two_before + 6, editor.at(24));
	STRCMP_EQUAL("", misrendered({2, 9}, {2, 9}).c_str());
}

namespace {
// The arranger's row showing an output, on the tests' arrangement scrolled to its top.
int32_t arrangerRowOf(Output* output) {
	for (int32_t y = 0; y < kDisplayHeight; ++y) {
		if (arrangerView.outputsOnScreen[y] == output) {
			return y;
		}
	}
	FAIL("the output has no row on the arranger");
	return 0;
}
} // namespace

// The arranger's automation view belongs to the arranger: an arranger edit undone or redone there goes back to the
// arranger, as the clip button does. It went to the current clip's view, as if leaving a clip's automation view, and
// with no current clip read the clip through null (E339 on the device).
TEST(AutomationViewTests, AnArrangerEditUndoneAndRedoneInTheArrangementsEditorGoesBackToTheArranger) {
	Instruments world;
	const int32_t i = world.synth->clipInstances.insertAtKey(0);
	ClipInstance* instance = world.synth->clipInstances.getElement(i);
	instance->length = 384;
	instance->clip = world.synth_clip;
	world.song->setCurrentClip(nullptr);
	world.song->xZoom[NAVIGATION_ARRANGEMENT] = 12;
	world.song->xScroll[NAVIGATION_ARRANGEMENT] = 0;
	world.song->arrangementYScroll = 0;
	deluge::gui::setRootUILowLevel(&arrangerView);
	arrangerView.opened();
	struct Leave {
		~Leave() {
			view.setActiveModControllableTimelineCounter(nullptr);
			automationView.initPadSelection();
			automationView.onArrangerView = false;
			firmware_host::showNoUI();
		}
	} leave;

	// The instance's head tapped deletes it.
	const int32_t y = arrangerRowOf(world.synth);
	arrangerView.padAction(0, y, 127);
	arrangerView.padAction(0, y, 0);
	LONGS_EQUAL(0, world.synth->clipInstances.getNumElements());

	press(button::CLIP_VIEW);
	release(button::CLIP_VIEW);
	finishAnimations();
	CHECK(getRootUI() == &automationView);
	CHECK(automationView.onArrangerView);
	undo();
	LONGS_EQUAL(1, world.synth->clipInstances.getNumElements());
	CHECK(getRootUI() == &arrangerView);
	CHECK(!automationView.onArrangerView);

	press(button::CLIP_VIEW);
	release(button::CLIP_VIEW);
	finishAnimations();
	CHECK(getRootUI() == &automationView);
	redo();
	LONGS_EQUAL(0, world.synth->clipInstances.getNumElements());
	CHECK(getRootUI() == &arrangerView);
}

// An edit made in the arranger's automation view, undone and redone from the arranger, goes back to that view, on the
// song's parameters. It went to a clip's automation view, reading the current clip through null with none entered.
TEST(AutomationViewTests, AnEditInTheArrangementsEditorUndoneFromTheArrangerGoesBackToIt) {
	Instruments world;
	NoClipEntered shown(world);
	tap(2, 7);
	CHECK(NoClipEntered::automated(kDecimation));

	press(button::CLIP_VIEW);
	release(button::CLIP_VIEW);
	finishAnimations();
	CHECK(getRootUI() == &arrangerView);
	undo();
	CHECK(!NoClipEntered::automated(kDecimation));
	CHECK(getRootUI() == &automationView);
	CHECK(automationView.onArrangerView);

	press(button::CLIP_VIEW);
	release(button::CLIP_VIEW);
	finishAnimations();
	CHECK(getRootUI() == &arrangerView);
	redo();
	CHECK(NoClipEntered::automated(kDecimation));
	CHECK(getRootUI() == &automationView);
	CHECK(automationView.onArrangerView);
}
