// Seeded random sequences of the gestures a user makes, with checks after every gesture (GESTURE_TESTS.md). The
// engine (gestures.h) knows no view: this file has each view's gestures, the gestures of any view, and the scenarios
// which build a world for a sequence and choose its gestures and checks.
//
// To cover another view, add a function returning its ViewGestures, as automationEditor() and clipView() do, and the
// gestures of the buttons which reach it to anywhere(). To cover another kind of edit, add a Scenario and its line in
// kScenarios: what it builds, which views' gestures it offers, and what it checks after each.
#include "CppUTest/TestHarness.h"
#include "automation_view.h"
#include "controls.h"
#include "firmware_host.h"
#include "gestures.h"
#include "gui/ui/browser/browser.h"
#include "gui/ui/sound_editor.h"
#include "gui/ui/ui.h"
#include "gui/views/arranger_view.h"
#include "gui/views/automation_view.h"
#include "gui/views/instrument_clip_view.h"
#include "gui/views/session_view.h"
#include "gui/views/view.h"
#include "hid/button.h"
#include "instruments.h"
#include "model/clip/clip_instance.h"
#include "model/clip/instrument_clip.h"
#include "model/song/song.h"
#include "playback/playback_handler.h"
#include "storage/flash_storage.h"
#include <algorithm>
#include <array>
#include <cstdio>
#include <fstream>
#include <memory>
#include <optional>
#include <random>
#include <sstream>
#include <string>
#include <vector>

using gestures::Args;
using gestures::Gesture;
using gestures::Pick;
using gestures::Sequence;
using gestures::ViewGestures;

namespace {
// What the gestures act on: the song, the clip a scenario edits, nullptr for the arrangement, and playback while it
// plays.
struct Stage {
	Instruments& world;
	Clip* clip = nullptr;
	std::optional<Playback> playback;
	// Playback plays the arrangement, its song's parameters, rather than the clip: a scenario which makes and deletes
	// clips, so that playback doesn't outlive the clip it plays.
	bool arrangement = false;
};

// Whether a view is in front: the root, with nothing opened over it, as the pads and buttons go to what's in front.
[[nodiscard]] bool showing(const deluge::gui::UI& ui) {
	return deluge::gui::getRootUI() == &ui && getCurrentUI() == &ui;
}

// Gestures of no view: undo and redo, transport, doubling, and the buttons which change view.
std::vector<Gesture> anywhere(Stage& stage) {
	return {
	    {.name = "undo", .weight = 2, .make = [](const Args&) { undo(); }},
	    {.name = "redo", .make = [](const Args&) { redo(); }},
	    {.name = "playOrStop",
	     .make =
	         [&stage](const Args&) {
		         if (stage.playback) {
			         stage.playback.reset();
		         }
		         else {
			         stage.playback.emplace(stage.world, stage.arrangement ? nullptr : stage.clip);
		         }
	         }},
	    // Playback going on for a while, which only a sequence playing does.
	    {.name = "advance",
	     .arity = 1,
	     .choose =
	         [](Pick& pick, Args& a) {
		         a[0] = pick.between(1, static_cast<int32_t>(4 * kSamplesPerStep));
		         return true;
	         },
	     .make =
	         [&stage](const Args& a) {
		         if (stage.playback) {
			         stage.playback->play(static_cast<uint32_t>(a[0]));
			         Playback::showAutomation();
		         }
	         }},
	    {.name = "record",
	     // An audio clip records audio, which the tests don't build.
	     .choose = [&stage](Pick&, Args&) { return stage.clip == nullptr || stage.clip->type != ClipType::AUDIO; },
	     .make =
	         [](const Args&) {
		         press(button::RECORD);
		         release(button::RECORD);
	         }},
	    {.name = "double",
	     .choose = [&stage](Pick&, Args&) { return stage.clip == nullptr || stage.clip->loopLength <= 768; },
	     .make = [](const Args&) { doubleClip(); }},
	    {.name = "toggleClipView",
	     .choose = [&stage](Pick&, Args&) { return stage.clip != nullptr && stage.clip->type == ClipType::INSTRUMENT; },
	     .make =
	         [](const Args&) {
		         press(button::CLIP_VIEW);
		         release(button::CLIP_VIEW);
		         finishAnimations();
	         }},
	    // Only replayed: generated, its out-of-bounds read with a drum's depth route showing ends searches
	    // (FreezeTests.AffectEntirePressedOnADrumsDepthRouteReadsOnlyTheKitsParameters).
	    {.name = "affectEntire",
	     .weight = 0,
	     .make =
	         [](const Args&) {
		         press(button::AFFECT_ENTIRE);
		         release(button::AFFECT_ENTIRE);
	         }},
	};
}

// Whatever is opened over a view: the menus its select button or a shortcut opens (the sound editor), and what they
// open in turn, e.g. renaming a drum. Walked as a user walks them: the select encoder turned and pressed, back, the
// pads (shortcuts to other items), the gold knobs and the other encoders, each going to what's in front.
ViewGestures menus() {
	auto turn = [](Pick& pick, Args& a) {
		a[0] = pick.between(-3, 3);
		return a[0] != 0;
	};
	return {
	    .name = "menus",
	    .showing = [] { return getCurrentUI() != deluge::gui::getRootUI(); },
	    .gestures =
	        {
	            {.name = "mTurn",
	             .arity = 1,
	             .weight = 6,
	             .choose = turn,
	             .make =
	                 [](const Args& a) {
		                 getCurrentUI()->selectEncoderAction(a[0]);
		                 finishAnimations();
	                 }},
	            {.name = "mSelect",
	             .weight = 3,
	             .make =
	                 [](const Args&) {
		                 press(button::SELECT_ENC);
		                 release(button::SELECT_ENC);
		                 finishAnimations();
	                 }},
	            {.name = "mBack",
	             .weight = 2,
	             .make =
	                 [](const Args&) {
		                 press(button::BACK);
		                 release(button::BACK);
		                 finishAnimations();
	                 }},
	            {.name = "mPad",
	             .arity = 2,
	             .weight = 2,
	             .choose =
	                 [](Pick& pick, Args& a) {
		                 a = {pick.below(kDisplayWidth), pick.below(kDisplayHeight)};
		                 return true;
	                 },
	             .make =
	                 [](const Args& a) {
		                 getCurrentUI()->padAction(a[0], a[1], 127);
		                 if (getCurrentUI() != nullptr) {
			                 getCurrentUI()->padAction(a[0], a[1], 0);
		                 }
		                 finishAnimations();
	                 }},
	            {.name = "mKnob",
	             .arity = 2,
	             .choose =
	                 [](Pick& pick, Args& a) {
		                 a = {pick.below(2), pick.direction()};
		                 return true;
	                 },
	             .make = [](const Args& a) { getCurrentUI()->modEncoderAction(a[0], a[1]); }},
	            {.name = "mHorizontal",
	             .arity = 1,
	             .choose = turn,
	             .make =
	                 [](const Args& a) {
		                 getCurrentUI()->horizontalEncoderAction(a[0]);
		                 finishAnimations();
	                 }},
	            {.name = "mVertical",
	             .arity = 1,
	             .choose = turn,
	             .make =
	                 [](const Args& a) {
		                 getCurrentUI()->verticalEncoderAction(a[0], false);
		                 finishAnimations();
	                 }},
	        },
	};
}

// Back out of any menus left open, as a user would, before a scenario takes its world down.
void closeMenus() {
	for (int32_t i = 0; i < 16 && getCurrentUI() != deluge::gui::getRootUI(); ++i) {
		press(button::BACK);
		release(button::BACK);
		finishAnimations();
	}
}

// The automation editor's gestures.
ViewGestures automationEditor() {
	auto pad = [](Pick& pick, Args& a) {
		a[0] = pick.below(kDisplayWidth);
		a[1] = pick.below(kDisplayHeight);
		return true;
	};
	auto direction = [](Pick& pick, Args& a) {
		a[0] = pick.direction();
		return true;
	};
	return {
	    .name = "automation view",
	    .showing = [] { return showing(automationView); },
	    .gestures =
	        {
	            {.name = "tap", .arity = 2, .weight = 3, .choose = pad, .make = [](const Args& a) { tap(a[0], a[1]); }},
	            {.name = "longPress",
	             .arity = 4,
	             .choose =
	                 [](Pick& pick, Args& a) {
		                 a = {pick.below(kDisplayWidth), pick.below(kDisplayHeight), pick.below(kDisplayWidth),
		                      pick.below(kDisplayHeight)};
		                 return true;
	                 },
	             .make = [](const Args& a) { longPress(a[0], a[1], a[2], a[3]); }},
	            {.name = "knobOnHeld",
	             .arity = 4,
	             .choose =
	                 [](Pick& pick, Args& a) {
		                 a = {pick.below(kDisplayWidth), pick.below(kDisplayHeight), pick.below(2),
		                      pick.between(-20, 20)};
		                 return true;
	                 },
	             .make = [](const Args& a) { knobOnHeld(a[0], a[1], a[2], a[3]); }},
	            {.name = "knob",
	             .arity = 2,
	             .choose =
	                 [](Pick& pick, Args& a) {
		                 a = {pick.below(2), pick.between(-10, 10)};
		                 return true;
	                 },
	             .make = [](const Args& a) { automationView.modEncoderAction(a[0], a[1]); }},
	            {.name = "padSelection",
	             .make =
	                 [](const Args&) {
		                 press(button::SHIFT);
		                 tap(0, kPadSelectionPadY);
		                 release(button::SHIFT);
	                 }},
	            {.name = "interpolation",
	             .make =
	                 [](const Args&) {
		                 press(button::SHIFT);
		                 tap(0, kInterpolationPadY);
		                 release(button::SHIFT);
	                 }},
	            {.name = "length", .arity = 1, .choose = direction, .make = [](const Args& a) { shorten(a[0]); }},
	            {.name = "shiftAuto", .arity = 1, .choose = direction, .make = [](const Args& a) { shiftAuto(a[0]); }},
	            {.name = "scroll", .arity = 1, .choose = direction, .make = [](const Args& a) { scroll(a[0]); }},
	            {.name = "zoom", .arity = 1, .choose = direction, .make = [](const Args& a) { zoom(a[0]); }},
	            {.name = "copy", .make = [](const Args&) { copyAuto(); }},
	            {.name = "paste", .make = [](const Args&) { pasteAuto(); }},
	            {.name = "delete", .make = [](const Args&) { deleteAuto(); }},
	            {.name = "select",
	             .arity = 1,
	             .choose = direction,
	             .make = [](const Args& a) { automationView.selectEncoderAction(a[0]); }},
	        },
	};
}

// The clip view's gestures, each named "cv...".
ViewGestures clipView(Stage& stage) {
	auto direction = [](Pick& pick, Args& a) {
		a[0] = pick.direction();
		return true;
	};
	auto knob = [](Pick& pick, Args& a) {
		a[0] = pick.below(2);
		return true;
	};
	return {
	    .name = "clip view",
	    .showing = [] { return showing(instrumentClipView); },
	    .gestures =
	        {
	            // Into the menus: the select button opens the clip's sound's (or drum's) menu, and shift and a pad its
	            // item under the pad.
	            {.name = "cvMenu",
	             .make =
	                 [](const Args&) {
		                 press(button::SELECT_ENC);
		                 release(button::SELECT_ENC);
		                 finishAnimations();
	                 }},
	            {.name = "cvShortcut",
	             .arity = 2,
	             .choose =
	                 [](Pick& pick, Args& a) {
		                 a = {pick.below(kDisplayWidth), pick.below(kDisplayHeight)};
		                 return true;
	                 },
	             .make =
	                 [](const Args& a) {
		                 press(button::SHIFT);
		                 instrumentClipView.padAction(a[0], a[1], 127);
		                 instrumentClipView.padAction(a[0], a[1], 0);
		                 release(button::SHIFT);
		                 finishAnimations();
	                 }},
	            {.name = "cvNote",
	             .arity = 2,
	             .weight = 2,
	             .choose =
	                 [](Pick& pick, Args& a) {
		                 a = {pick.below(kDisplayWidth), pick.below(kDisplayHeight)};
		                 return true;
	                 },
	             .make = [](const Args& a) { ClipViewPads::note(a[0], a[1]); }},
	            {.name = "cvTurnOnNote",
	             .arity = 3,
	             .choose =
	                 [](Pick& pick, Args& a) {
		                 a = {pick.below(kDisplayWidth), pick.below(kDisplayHeight), pick.between(-15, 15)};
		                 return true;
	                 },
	             .make = [](const Args& a) { ClipViewPads::turnOnNote(a[0], a[1], a[2]); }},
	            {.name = "cvNudge",
	             .arity = 3,
	             .choose =
	                 [](Pick& pick, Args& a) {
		                 a = {pick.below(kDisplayWidth), pick.below(kDisplayHeight), pick.direction()};
		                 return true;
	                 },
	             .make =
	                 [](const Args& a) {
		                 instrumentClipView.padAction(a[0], a[1], 127);
		                 press(button::X_ENC);
		                 instrumentClipView.horizontalEncoderAction(a[2]);
		                 release(button::X_ENC);
		                 instrumentClipView.padAction(a[0], a[1], 0);
	                 }},
	            {.name = "cvShiftNotes",
	             .arity = 1,
	             .choose = direction,
	             .make =
	                 [](const Args& a) {
		                 press(button::Y_ENC);
		                 instrumentClipView.horizontalEncoderAction(a[0]);
		                 release(button::Y_ENC);
	                 }},
	            {.name = "cvRowLength",
	             .arity = 2,
	             .choose =
	                 [](Pick& pick, Args& a) {
		                 a = {pick.below(kDisplayHeight), pick.direction()};
		                 return true;
	                 },
	             .make = [](const Args& a) { ClipViewPads::rowLength(a[0], a[1]); }},
	            {.name = "cvAudition",
	             .arity = 1,
	             .choose =
	                 [](Pick& pick, Args& a) {
		                 a[0] = pick.below(kDisplayHeight);
		                 return true;
	                 },
	             .make = [](const Args& a) { ClipViewPads::audition(a[0]); }},
	            {.name = "cvKnob",
	             .arity = 2,
	             .choose =
	                 [](Pick& pick, Args& a) {
		                 a = {pick.below(2), pick.between(-10, 10)};
		                 return true;
	                 },
	             .make = [](const Args& a) { instrumentClipView.modEncoderAction(a[0], a[1]); }},
	            {.name = "cvKnobMode",
	             .arity = 1,
	             .choose =
	                 [](Pick& pick, Args& a) {
		                 a[0] = pick.below(8);
		                 return true;
	                 },
	             .make =
	                 [](const Args& a) {
		                 ModControllable* controls = view.activeModControllableModelStack.modControllable;
		                 if (controls != nullptr && controls->getModKnobMode() != nullptr) {
			                 *controls->getModKnobMode() = static_cast<uint8_t>(a[0]);
			                 view.setKnobIndicatorLevels();
		                 }
	                 }},
	            {.name = "cvScroll",
	             .arity = 1,
	             .choose = direction,
	             .make =
	                 [](const Args& a) {
		                 instrumentClipView.horizontalEncoderAction(a[0]);
		                 finishAnimations();
	                 }},
	            {.name = "cvZoom",
	             .arity = 1,
	             .choose = direction,
	             .make =
	                 [](const Args& a) {
		                 press(button::X_ENC);
		                 instrumentClipView.horizontalEncoderAction(a[0]);
		                 finishAnimations();
		                 release(button::X_ENC);
	                 }},
	            {.name = "cvLength",
	             .arity = 1,
	             .choose = direction,
	             .make =
	                 [](const Args& a) {
		                 press(button::SHIFT);
		                 instrumentClipView.horizontalEncoderAction(a[0]);
		                 release(button::SHIFT);
		                 finishAnimations();
	                 }},
	            {.name = "cvCopy",
	             .arity = 1,
	             .choose = knob,
	             .make =
	                 [](const Args& a) {
		                 press(button::LEARN);
		                 instrumentClipView.modEncoderButtonAction(a[0], true);
		                 instrumentClipView.modEncoderButtonAction(a[0], false);
		                 release(button::LEARN);
	                 }},
	            {.name = "cvPaste",
	             .arity = 1,
	             .choose = knob,
	             .make =
	                 [](const Args& a) {
		                 press(button::SHIFT);
		                 press(button::LEARN);
		                 instrumentClipView.modEncoderButtonAction(a[0], true);
		                 instrumentClipView.modEncoderButtonAction(a[0], false);
		                 release(button::LEARN);
		                 release(button::SHIFT);
	                 }},
	            {.name = "cvDeleteAuto",
	             .arity = 1,
	             .choose = knob,
	             .make =
	                 [](const Args& a) {
		                 press(button::SHIFT);
		                 instrumentClipView.modEncoderButtonAction(a[0], true);
		                 instrumentClipView.modEncoderButtonAction(a[0], false);
		                 release(button::SHIFT);
	                 }},
	            {.name = "cvAffectEntire",
	             .choose =
	                 [&stage](Pick&, Args&) {
		                 return stage.clip != nullptr && stage.clip->output->type == OutputType::KIT;
	                 },
	             .make =
	                 [](const Args&) {
		                 press(button::AFFECT_ENTIRE);
		                 release(button::AFFECT_ENTIRE);
	                 }},
	        },
	};
}

// A world a sequence starts from, built from its first line, which adds the gestures and checks it needs.
class Scenario {
public:
	virtual ~Scenario() = default;
	Scenario() = default;
	Scenario(const Scenario&) = delete;
	Scenario& operator=(const Scenario&) = delete;
	Scenario(Scenario&&) = delete;
	Scenario& operator=(Scenario&&) = delete;
};

// "setup automation LANE LENGTH SHIFT NUDGE CLEAR": one parameter's automation, edited in the automation editor and
// the clip view, during playback and recording, its clip LENGTH ticks long; SHIFT, NUDGE and CLEAR are the clip view's
// automation settings. It checks the parameter's automation nodes run strictly up its loop after each gesture: out
// of place, they freeze a build with sequentiality tests (E378, E433), and break interpolation.
class AutomationScenario : public Scenario {
public:
	// Lanes: 0 synth LPF, 1 synth route (LFO1 to pan), 2 kit row LPF, 3 kit LPF (affect entire), 4 MIDI CC 74,
	// 5 the arrangement's LPF, 6 audio clip LPF, 7 synth depth route (envelope 1 to LFO1 to pan), 8 kit row route
	// (velocity to volume, which a sample drum has), 9 synth expression X, 10 CV clip expression Y, 11 kit row depth
	// route (LFO1 to velocity to volume).
	static constexpr int32_t kLanes = 12;

	static std::string randomSetup(Pick& pick) {
		const std::array<int32_t, 5> lengths{96, 100, 192, 384, 36};
		const int32_t lane = pick.below(kLanes);
		const int32_t length = lengths.at(pick.below(lengths.size()));
		std::array<char, 64> b{};
		snprintf(b.data(), b.size(), "%d %d %d %d %d", lane, length, pick.below(2), pick.below(2), pick.below(2));
		return b.data();
	}

	AutomationScenario(Instruments& world, Sequence& sequence, std::istringstream& args) : stage_{.world = world} {
		int32_t length = 0;
		int32_t shift = 0;
		int32_t nudge = 0;
		int32_t clear = 0;
		args >> lane_ >> length >> shift >> nudge >> clear;
		*world.synth->getModKnobMode() = 3;
		*world.drum->getModKnobMode() = 3;
		shift_.emplace(FlashStorage::automationShift, shift != 0);
		nudge_.emplace(FlashStorage::automationNudgeNote, nudge != 0);
		clear_.emplace(FlashStorage::automationClear, clear != 0);
		open(length);

		sequence.addView(menus());
		sequence.addView(automationEditor());
		sequence.addView(clipView(stage_));
		for (Gesture& gesture : anywhere(stage_)) {
			sequence.addAnywhere(std::move(gesture));
		}
		sequence.addAfterEach([this](const std::string& gesture) {
			// The clip button goes back from the clip view to the automation overview: the parameter is opened again.
			if (showing(automationView) && automationView.onAutomationOverview()) {
				tap(kLpfPad[0], kLpfPad[1]);
			}
			// The time a person takes before the next gesture, during which playback goes on.
			if (gestures::options().gap_ticks > 0 && stage_.playback && gesture != "advance") {
				stage_.playback->play(gestures::options().gap_ticks * kSamplesPerTick);
				Playback::showAutomation();
			}
		});
		sequence.addCheck(
		    {.name = "automation nodes misplaced", .wrong = [this] { return editor_->nodesMisplaced(); }});
		sequence.setState([this] { return state(); });
	}
	~AutomationScenario() override {
		closeMenus();
		if (showing(instrumentClipView)) {
			press(button::CLIP_VIEW);
			release(button::CLIP_VIEW);
			finishAnimations();
		}
		stage_.playback.reset();
		editor_.reset();
		stage_.world.kit_clip->affectEntire = false;
		// The clip view's copied automation is kept to paste into any clip, outliving the world it was copied in, which
		// the leak check would count.
		if (instrumentClipView.copiedParamAutomation.nodes != nullptr) {
			delugeDealloc(instrumentClipView.copiedParamAutomation.nodes);
			instrumentClipView.copiedParamAutomation = {};
		}
	}
	AutomationScenario(const AutomationScenario&) = delete;
	AutomationScenario& operator=(const AutomationScenario&) = delete;
	AutomationScenario(AutomationScenario&&) = delete;
	AutomationScenario& operator=(AutomationScenario&&) = delete;

private:
	// The automation editor opened on the lane's parameter.
	void open(int32_t length) {
		Instruments& world = stage_.world;
		auto drumRow = [&world] {
			world.kit->selectedDrum = world.drum;
			world.kit_clip->affectEntire = false;
			return world.kit_clip;
		};
		switch (lane_) {
		case 0:
			stage_.clip = world.synth_clip;
			editor_.emplace(world, stage_.clip, params::Kind::PATCHED, params::LOCAL_LPF_FREQ, length);
			break;
		case 1:
			stage_.clip = world.synth_clip;
			editor_.emplace(world, stage_.clip, params::Kind::PATCH_CABLE, lfoToPan(), length);
			break;
		case 2:
			stage_.clip = drumRow();
			editor_.emplace(world, stage_.clip, params::Kind::PATCHED, params::LOCAL_LPF_FREQ, length);
			break;
		case 3:
			stage_.clip = world.kit_clip;
			world.kit_clip->affectEntire = true;
			editor_.emplace(world, stage_.clip, params::Kind::UNPATCHED_GLOBAL, params::UNPATCHED_LPF_FREQ, length);
			break;
		case 4:
			stage_.clip = world.addMidiClip();
			editor_.emplace(world, stage_.clip, params::Kind::MIDI, 74, length);
			break;
		case 5:
			stage_.clip = nullptr;
			editor_.emplace(world, params::Kind::UNPATCHED_GLOBAL, params::UNPATCHED_LPF_FREQ);
			break;
		case 6:
			stage_.clip = world.audio_clip;
			editor_.emplace(world, stage_.clip, params::Kind::UNPATCHED_GLOBAL, params::UNPATCHED_LPF_FREQ, length);
			break;
		case 7:
			stage_.clip = world.synth_clip;
			editor_.emplace(world, stage_.clip, params::Kind::PATCH_CABLE, envelopeToLfoToPan(), length);
			break;
		case 8:
			stage_.clip = drumRow();
			editor_.emplace(world, stage_.clip, params::Kind::PATCH_CABLE, velocityToVolume(), length);
			break;
		case 9:
			stage_.clip = world.synth_clip;
			editor_.emplace(world, stage_.clip, params::Kind::EXPRESSION,
			                static_cast<int32_t>(Expression::X_PITCH_BEND), length);
			break;
		case 10:
			stage_.clip = world.addCvClip();
			editor_.emplace(world, stage_.clip, params::Kind::EXPRESSION,
			                static_cast<int32_t>(Expression::Y_SLIDE_TIMBRE), length);
			break;
		default:
			stage_.clip = drumRow();
			editor_.emplace(world, stage_.clip, params::Kind::PATCH_CABLE, lfoToVelocityToVolume(), length);
			break;
		}
	}

	// The state a gesture is made in, for a trace: the view showing, playback, the clip's length and the parameter
	// shown, and the parameter's nodes.
	[[nodiscard]] std::string state() const {
		const Clip* clip = stage_.clip != nullptr ? stage_.clip : stage_.world.synth_clip;
		const char* shown = showing(instrumentClipView) ? "clip view"
		                    : showing(automationView)   ? "automation view"
		                                                : "another view";
		const bool affect_entire = stage_.clip != nullptr && stage_.clip->output->type == OutputType::KIT
		                           && static_cast<const InstrumentClip*>(stage_.clip)->affectEntire;
		std::array<char, 160> b{};
		snprintf(b.data(), b.size(), "  [%s, %s%s, loop %d, shown kind %d id %d%s] nodes: ", shown,
		         stage_.playback ? "playing" : "stopped",
		         playbackHandler.recording != RecordingMode::OFF ? " recording" : "",
		         stage_.clip != nullptr ? stage_.clip->loopLength : -1,
		         static_cast<int32_t>(clip->lastSelectedParamKind), clip->lastSelectedParamID,
		         affect_entire ? ", affect entire" : "");
		return b.data() + editor_->nodes() + "\n";
	}

	Stage stage_;
	int32_t lane_ = 0;
	std::optional<SettingFor> shift_;
	std::optional<SettingFor> nudge_;
	std::optional<SettingFor> clear_;
	std::optional<ParamEditor> editor_;
};

// The pads and encoders of whichever view is in front, as the firmware sends them there (MatrixDriver::padAction()).
void pad(int32_t x, int32_t y, bool on) {
	getCurrentUI()->padAction(x, y, on ? 127 : 0);
}
void turnHorizontal(int32_t offset) {
	getCurrentUI()->horizontalEncoderAction(offset);
	finishAnimations();
}
void turnVertical(int32_t offset) {
	getCurrentUI()->verticalEncoderAction(offset, false);
	finishAnimations();
}

// A gesture's presses and turns, made in order as the device gets them: if the firmware waits for input during one
// (yield()), those after it are given while it waits, as the scheduler goes on handling input meanwhile, and the
// gesture goes on after the last one given. A wait the gesture's own presses don't end, e.g. the grid's for a new
// clip's type, the user ends with back, which cancels it.
void inOrder(const std::vector<std::function<void()>>& steps) {
	size_t next = 0;
	while (next < steps.size()) {
		const size_t current = next++;
		firmware_host::clearInputWhileWaiting();
		for (size_t later = next; later < steps.size(); ++later) {
			firmware_host::giveWhileWaiting([&steps, &next, later] {
				steps.at(later)();
				next = later + 1;
			});
		}
		firmware_host::giveWhileWaiting([] {
			press(button::BACK);
			release(button::BACK);
		});
		steps.at(current)();
	}
	firmware_host::clearInputWhileWaiting();
}

// The arranger's gestures: its pads make, lengthen, move, clone and delete clip instances, enter their clips, and mute
// and audition its rows; its encoders scroll, zoom and insert or delete time.
ViewGestures arranger() {
	auto cell = [](Pick& pick, Args& a) {
		a = {pick.below(kDisplayWidth), pick.below(kDisplayHeight)};
		return true;
	};
	auto direction = [](Pick& pick, Args& a) {
		a[0] = pick.direction();
		return true;
	};
	return {
	    .name = "arranger",
	    .showing = [] { return showing(arrangerView); },
	    .gestures =
	        {
	            // A tap: on an empty pad, a clip instance made; on an instance's head, deleted; elsewhere on it, its
	            // clip entered.
	            {.name = "arTap",
	             .arity = 2,
	             .weight = 4,
	             .choose = cell,
	             .make =
	                 [](const Args& a) {
		                 pad(a[0], a[1], true);
		                 pad(a[0], a[1], false);
		                 finishAnimations();
	                 }},
	            // Held past a short press and let go, which does nothing more than the press did.
	            {.name = "arHold",
	             .arity = 2,
	             .choose = cell,
	             .make =
	                 [](const Args& a) {
		                 pad(a[0], a[1], true);
		                 AudioEngine::audioSampleTimer += kShortPressTime + 1;
		                 pad(a[0], a[1], false);
	                 }},
	            // An instance held and a pad to its right pressed: the instance lengthened or shortened to it.
	            {.name = "arResize",
	             .arity = 3,
	             .weight = 2,
	             .choose =
	                 [](Pick& pick, Args& a) {
		                 a = {pick.below(kDisplayWidth - 1), pick.below(kDisplayHeight), 0};
		                 a[2] = pick.between(a[0] + 1, kDisplayWidth - 1);
		                 return true;
	                 },
	             .make =
	                 [](const Args& a) {
		                 pad(a[0], a[1], true);
		                 pad(a[2], a[1], true);
		                 pad(a[2], a[1], false);
		                 pad(a[0], a[1], false);
	                 }},
	            // An instance held and the horizontal encoder turned: the instance dragged along its row.
	            {.name = "arDrag",
	             .arity = 3,
	             .weight = 2,
	             .choose =
	                 [](Pick& pick, Args& a) {
		                 a = {pick.below(kDisplayWidth), pick.below(kDisplayHeight), pick.between(-3, 3)};
		                 return a[2] != 0;
	                 },
	             .make =
	                 [](const Args& a) {
		                 pad(a[0], a[1], true);
		                 for (int32_t i = 0; i < std::abs(a[2]); ++i) {
			                 turnHorizontal(a[2] > 0 ? 1 : -1);
		                 }
		                 pad(a[0], a[1], false);
	                 }},
	            // An instance held and the vertical encoder turned: the instance dragged to another row.
	            {.name = "arDragRow",
	             .arity = 3,
	             .choose =
	                 [](Pick& pick, Args& a) {
		                 a = {pick.below(kDisplayWidth), pick.below(kDisplayHeight), pick.direction()};
		                 return true;
	                 },
	             .make =
	                 [](const Args& a) {
		                 pad(a[0], a[1], true);
		                 turnVertical(a[2]);
		                 pad(a[0], a[1], false);
	                 }},
	            // Shift and an instance pressed: its clip cloned for it alone, a white instance.
	            {.name = "arClone",
	             .arity = 2,
	             .choose = cell,
	             .make =
	                 [](const Args& a) {
		                 press(button::SHIFT);
		                 pad(a[0], a[1], true);
		                 pad(a[0], a[1], false);
		                 release(button::SHIFT);
	                 }},
	            // An instance held and the song button pressed: its clip moved to the session.
	            {.name = "arToSession",
	             .arity = 2,
	             .choose = cell,
	             .make =
	                 [](const Args& a) {
		                 pad(a[0], a[1], true);
		                 press(button::SESSION_VIEW);
		                 release(button::SESSION_VIEW);
		                 pad(a[0], a[1], false);
		                 finishAnimations();
	                 }},
	            // Shift and the horizontal encoder: time inserted or deleted at the screen's left, while stopped.
	            {.name = "arTime",
	             .arity = 1,
	             .choose = direction,
	             .make =
	                 [](const Args& a) {
		                 press(button::SHIFT);
		                 turnHorizontal(a[0]);
		                 release(button::SHIFT);
	                 }},
	            {.name = "arScroll",
	             .arity = 1,
	             .weight = 2,
	             .choose = direction,
	             .make = [](const Args& a) { turnHorizontal(a[0]); }},
	            {.name = "arZoom",
	             .arity = 1,
	             .choose = direction,
	             .make =
	                 [](const Args& a) {
		                 press(button::X_ENC);
		                 turnHorizontal(a[0]);
		                 release(button::X_ENC);
	                 }},
	            {.name = "arScrollRows",
	             .arity = 1,
	             .choose = direction,
	             .make = [](const Args& a) { turnVertical(a[0]); }},
	            // The sidebar: a row's mute pad, and its audition pad.
	            {.name = "arMute",
	             .arity = 1,
	             .choose =
	                 [](Pick& pick, Args& a) {
		                 a[0] = pick.below(kDisplayHeight);
		                 return true;
	                 },
	             .make =
	                 [](const Args& a) {
		                 pad(kDisplayWidth, a[0], true);
		                 pad(kDisplayWidth, a[0], false);
	                 }},
	            {.name = "arAudition",
	             .arity = 1,
	             .choose =
	                 [](Pick& pick, Args& a) {
		                 a[0] = pick.below(kDisplayHeight);
		                 return true;
	                 },
	             .make =
	                 [](const Args& a) {
		                 pad(kDisplayWidth + 1, a[0], true);
		                 pad(kDisplayWidth + 1, a[0], false);
	                 }},
	            // The clip button: the arranger's automation view, for the song's parameters, whether or not the song
	            // has a current clip.
	            {.name = "arAutomation",
	             .make =
	                 [](const Args&) {
		                 press(button::CLIP_VIEW);
		                 release(button::CLIP_VIEW);
		                 finishAnimations();
	                 }},
	        },
	};
}

// "setup arranger ZOOM SYNTH KIT AUDIO": the arranger, its zoom ZOOM ticks a column, with an instance of each output's
// clip starting at the column SYNTH, KIT or AUDIO, or none for -1. Its gestures and the clip view's, the song
// button between the arranger, the session and the clip view, playback and undo edit the arrangement. It checks each
// output's instances run in order up the arrangement without overlapping, each at least a tick long and of a clip of
// the song's on that output: else they freeze (E233, E232, E209, E049, E048, E045), and play wrongly.
// The session view's gestures, in either layout (rows or grid): its pads launch, arm and select clips, make clips on
// empty pads, and press its section and audition columns, alone or with another pad held; its buttons delete a held
// clip and choose an output for a new one; its encoders scroll, change the layout (with the song button held) and,
// with a pad held, change what the pad holds.
ViewGestures session() {
	auto anyPad = [](Pick& pick, Args& a) {
		a = {pick.below(kDisplayWidth + kSideBarWidth), pick.below(kDisplayHeight)};
		return true;
	};
	auto direction = [](Pick& pick, Args& a) {
		a[0] = pick.direction();
		return true;
	};
	return {
	    .name = "session",
	    .showing = [] { return showing(sessionView); },
	    .gestures =
	        {
	            {.name = "svTap",
	             .arity = 2,
	             .weight = 4,
	             .choose = anyPad,
	             .make =
	                 [](const Args& a) {
		                 inOrder({[&] { pad(a[0], a[1], true); }, [&] { pad(a[0], a[1], false); }});
		                 finishAnimations();
	                 }},
	            // One pad held while another is tapped: a clip copied to an empty pad, or both selected.
	            {.name = "svHoldTap",
	             .arity = 4,
	             .weight = 2,
	             .choose =
	                 [](Pick& pick, Args& a) {
		                 a = {pick.below(kDisplayWidth + kSideBarWidth), pick.below(kDisplayHeight),
		                      pick.below(kDisplayWidth + kSideBarWidth), pick.below(kDisplayHeight)};
		                 return a[0] != a[2] || a[1] != a[3];
	                 },
	             .make =
	                 [](const Args& a) {
		                 inOrder({[&] { pad(a[0], a[1], true); }, [&] { pad(a[2], a[3], true); },
		                          [&] { pad(a[2], a[3], false); }, [&] { pad(a[0], a[1], false); }});
		                 finishAnimations();
	                 }},
	            // A pad held while an encoder turns: 0 the select encoder, 1 horizontal, 2 vertical.
	            {.name = "svHoldTurn",
	             .arity = 4,
	             .choose =
	                 [](Pick& pick, Args& a) {
		                 a = {pick.below(kDisplayWidth + kSideBarWidth), pick.below(kDisplayHeight), pick.below(3),
		                      pick.direction()};
		                 return true;
	                 },
	             .make =
	                 [](const Args& a) {
		                 inOrder({[&] { pad(a[0], a[1], true); },
		                          [&] {
			                          if (a[2] == 0) {
				                          getCurrentUI()->selectEncoderAction(static_cast<int8_t>(a[3]));
			                          }
			                          else if (a[2] == 1) {
				                          turnHorizontal(a[3]);
			                          }
			                          else {
				                          turnVertical(a[3]);
			                          }
		                          },
		                          [&] { pad(a[0], a[1], false); }});
		                 finishAnimations();
	                 }},
	            // A clip's pad held and the save button pressed, which deletes the clip.
	            {.name = "svDelete",
	             .arity = 2,
	             .choose = anyPad,
	             .make =
	                 [](const Args& a) {
		                 inOrder({[&] { pad(a[0], a[1], true); }, [] { press(button::SAVE); },
		                          [] { release(button::SAVE); }, [&] { pad(a[0], a[1], false); }});
		                 finishAnimations();
	                 }},
	            // An empty pad held and an output's button pressed: a new clip of that output's kind. 0 synth, 1 kit,
	            // 2 MIDI, 3 CV.
	            {.name = "svCreate",
	             .arity = 3,
	             .choose =
	                 [](Pick& pick, Args& a) {
		                 a = {pick.below(kDisplayWidth), pick.below(kDisplayHeight), pick.below(4)};
		                 return true;
	                 },
	             .make =
	                 [](const Args& a) {
		                 const std::array<deluge::hid::Button, 4> kinds{button::SYNTH, button::KIT, button::MIDI,
		                                                                button::CV};
		                 inOrder({[&] { pad(a[0], a[1], true); }, [&] { press(kinds.at(a[2])); },
		                          [&] { release(kinds.at(a[2])); }, [&] { pad(a[0], a[1], false); }});
		                 finishAnimations();
	                 }},
	            // The song button held while the select encoder turns: the other layout.
	            {.name = "svLayout",
	             .arity = 1,
	             .choose = direction,
	             .make =
	                 [](const Args& a) {
		                 press(button::SESSION_VIEW);
		                 getCurrentUI()->selectEncoderAction(static_cast<int8_t>(a[0]));
		                 release(button::SESSION_VIEW);
		                 finishAnimations();
	                 }},
	            {.name = "svScroll",
	             .arity = 1,
	             .weight = 2,
	             .choose = direction,
	             .make = [](const Args& a) { turnVertical(a[0]); }},
	            {.name = "svHorizontal",
	             .arity = 1,
	             .choose = direction,
	             .make = [](const Args& a) { turnHorizontal(a[0]); }},
	            {.name = "svSelect",
	             .arity = 1,
	             .choose = direction,
	             .make =
	                 [](const Args& a) {
		                 getCurrentUI()->selectEncoderAction(static_cast<int8_t>(a[0]));
		                 finishAnimations();
	                 }},
	            {.name = "svKnob",
	             .arity = 2,
	             .choose =
	                 [](Pick& pick, Args& a) {
		                 a = {pick.below(2), pick.direction()};
		                 return true;
	                 },
	             .make = [](const Args& a) { getCurrentUI()->modEncoderAction(a[0], a[1]); }},
	        },
	};
}

class ArrangerScenario : public Scenario {
public:
	static std::string randomSetup(Pick& pick) {
		const std::array<int32_t, 4> zooms{12, 24, 48, 96};
		std::array<char, 64> b{};
		snprintf(b.data(), b.size(), "%d %d %d %d", zooms.at(pick.below(zooms.size())), pick.between(-1, 15),
		         pick.between(-1, 15), pick.between(-1, 15));
		return b.data();
	}

	ArrangerScenario(Instruments& world, Sequence& sequence, std::istringstream& args)
	    : stage_{.world = world, .arrangement = true} {
		int32_t zoom = 12;
		std::array<int32_t, 3> starts{-1, -1, -1};
		args >> zoom >> starts[0] >> starts[1] >> starts[2];
		const std::array<std::pair<Output*, Clip*>, 3> outputs{
		    {{world.synth, world.synth_clip}, {world.kit, world.kit_clip}, {world.audio, world.audio_clip}}};
		for (size_t i = 0; i < outputs.size(); ++i) {
			if (starts.at(i) >= 0) {
				const int32_t at = outputs.at(i).first->clipInstances.insertAtKey(starts.at(i) * zoom);
				ClipInstance* instance = outputs.at(i).first->clipInstances.getElement(at);
				instance->length = outputs.at(i).second->loopLength;
				instance->clip = outputs.at(i).second;
			}
		}
		world.song->xZoom[NAVIGATION_ARRANGEMENT] = zoom;
		world.song->xScroll[NAVIGATION_ARRANGEMENT] = 0;
		world.song->lastClipInstanceEnteredStartPos = 0;
		// The clip last entered, which a song has once one has been, as the tests' world's synth clip is.
		world.song->setCurrentClip(world.synth_clip);
		// An audio clip armed records audio when a session plays, which the tests don't build.
		world.audio_clip->armedForRecording = false;
		deluge::gui::setRootUILowLevel(&arrangerView);
		arrangerView.opened();

		sequence.addView(menus());
		sequence.addView(arranger());
		// The arranger's automation view, for the song's parameters (arAutomation).
		sequence.addView(automationEditor());
		sequence.addView(session());
		sequence.addView(clipView(stage_));
		for (Gesture& gesture : anywhere(stage_)) {
			sequence.addAnywhere(std::move(gesture));
		}
		// The song button: from the arranger to the session, and back; from a clip, back where it was entered from.
		sequence.addAnywhere({.name = "song", .make = [](const Args&) {
			                      press(button::SESSION_VIEW);
			                      release(button::SESSION_VIEW);
			                      finishAnimations();
		                      }});
		sequence.addAfterEach([this](const std::string& gesture) {
			// The clip a clip view shows, which the clip view's gestures act on.
			stage_.clip = currentSong->getCurrentClip();
			if (gestures::options().gap_ticks > 0 && stage_.playback && gesture != "advance") {
				stage_.playback->play(gestures::options().gap_ticks * kSamplesPerTick);
			}
		});
		sequence.addCheck({.name = "clip instances misplaced", .wrong = [this] { return instancesMisplaced(); }});
		sequence.addCheck({.name = "clips misplaced", .wrong = [this] { return clipsMisplaced(); }});
		sequence.setState([this] { return state(); });
	}
	~ArrangerScenario() override {
		closeMenus();
		stage_.playback.reset();
		if (instrumentClipView.copiedParamAutomation.nodes != nullptr) {
			delugeDealloc(instrumentClipView.copiedParamAutomation.nodes);
			instrumentClipView.copiedParamAutomation = {};
		}
		currentUIMode = UI_MODE_NONE;
		view.setActiveModControllableTimelineCounter(nullptr);
		firmware_host::showNoUI();
		// An audition pad on an empty row looks for a preset to make a new instrument from, in the browser's folder,
		// which a global keeps; there's no card, so none is found (ArrangerView::createNewInstrument()).
		Browser::currentDir.clear();
	}
	ArrangerScenario(const ArrangerScenario&) = delete;
	ArrangerScenario& operator=(const ArrangerScenario&) = delete;
	ArrangerScenario(ArrangerScenario&&) = delete;
	ArrangerScenario& operator=(ArrangerScenario&&) = delete;

private:
	// What's wrong with any output's instances, or empty.
	[[nodiscard]] std::string instancesMisplaced() const {
		Song* song = stage_.world.song;
		for (Output* output = song->firstOutput; output != nullptr; output = output->next) {
			int32_t end = 0;
			for (int32_t i = 0; i < output->clipInstances.getNumElements(); ++i) {
				const ClipInstance* instance = output->clipInstances.getElement(i);
				std::array<char, 160> b{};
				const char* wrong = nullptr;
				if (instance->pos < 0) {
					wrong = "starts before the arrangement";
				}
				else if (instance->pos < end) {
					wrong = "starts before the one before it ends";
				}
				else if (instance->length < 1) {
					wrong = "is shorter than a tick";
				}
				else if (instance->pos + instance->length > kMaxSequenceLength) {
					wrong = "ends past the longest arrangement";
				}
				else if (instance->clip != nullptr
				         && (instance->clip->output != output
				             || (song->sessionClips.getIndexForClip(instance->clip) < 0
				                 && song->arrangementOnlyClips.getIndexForClip(instance->clip) < 0))) {
					wrong = "plays a clip not the song's on its output";
				}
				if (wrong != nullptr) {
					snprintf(b.data(), b.size(), "%s instance %d at %d, %d long, %s", output->name.get(), i,
					         instance->pos, instance->length, wrong);
					return b.data();
				}
				end = instance->pos + instance->length;
			}
		}
		return "";
	}

	// What's wrong with the song's clips, or empty: each is in one of its lists once and plays on one of its outputs,
	// and the current clip is one of them.
	[[nodiscard]] std::string clipsMisplaced() const {
		Song* song = stage_.world.song;
		std::vector<const Clip*> seen;
		for (ClipArray* list : {&song->sessionClips, &song->arrangementOnlyClips}) {
			for (int32_t i = 0; i < list->getNumElements(); ++i) {
				const Clip* clip = list->getClipAtIndex(i);
				if (clip == nullptr) {
					return "a null clip in the song's lists";
				}
				if (std::ranges::find(seen, clip) != seen.end()) {
					return "a clip twice in the song's lists";
				}
				seen.push_back(clip);
				bool on_an_output = false;
				for (Output* output = song->firstOutput; output != nullptr; output = output->next) {
					on_an_output = on_an_output || clip->output == output;
				}
				if (!on_an_output) {
					return "a clip of an output not in the song";
				}
			}
		}
		Clip* current = song->getCurrentClip();
		if (current != nullptr && std::ranges::find(seen, current) == seen.end()) {
			return "the current clip isn't one of the song's";
		}
		return "";
	}

	// The state a gesture is made in, for a trace: the view, playback, and each output's instances.
	[[nodiscard]] std::string state() const {
		const char* shown = showing(arrangerView)         ? "arranger"
		                    : showing(instrumentClipView) ? "clip view"
		                    : showing(sessionView)        ? "session"
		                    : showing(automationView)     ? "automation view"
		                                                  : "another view";
		const char* current = stage_.world.song->getCurrentClip() == nullptr ? ", no current clip" : "";
		const char* editing = showing(automationView) && automationView.inAutomationEditor() ? " editor" : "";
		std::string s = std::string("  [") + shown + editing + ", " + (stage_.playback ? "playing" : "stopped")
		                + (playbackHandler.recording != RecordingMode::OFF ? " recording" : "") + current + "]";
		for (Output* output = stage_.world.song->firstOutput; output != nullptr; output = output->next) {
			s += " |";
			for (int32_t i = 0; i < output->clipInstances.getNumElements(); ++i) {
				const ClipInstance* instance = output->clipInstances.getElement(i);
				s += " " + std::to_string(instance->pos) + "+" + std::to_string(instance->length);
			}
		}
		return s + "\n";
	}

	Stage stage_;
};

// The scenarios a setup line names, and a random setup of each for a generated sequence.
struct ScenarioKind {
	const char* name;
	std::string (*randomSetup)(Pick&);
	std::unique_ptr<Scenario> (*build)(Instruments&, Sequence&, std::istringstream&);
};
const std::array<ScenarioKind, 2> kScenarios{{
    {"automation", AutomationScenario::randomSetup,
     [](Instruments& world, Sequence& sequence, std::istringstream& args) -> std::unique_ptr<Scenario> {
	     return std::make_unique<AutomationScenario>(world, sequence, args);
     }},
    {"arranger", ArrangerScenario::randomSetup,
     [](Instruments& world, Sequence& sequence, std::istringstream& args) -> std::unique_ptr<Scenario> {
	     return std::make_unique<ArrangerScenario>(world, sequence, args);
     }},
}};

std::unique_ptr<Scenario> build(const std::string& setup, Instruments& world, Sequence& sequence) {
	std::istringstream line(setup);
	std::string word;
	std::string name;
	line >> word >> name;
	for (const ScenarioKind& kind : kScenarios) {
		if (name == kind.name) {
			return kind.build(world, sequence, line);
		}
	}
	FAIL(("no scenario named in: " + setup).c_str());
	return nullptr;
}
} // namespace

void gestures::runSequence(Pick& pick, uint32_t steps, const std::function<bool()>& keep_going,
                           const std::function<void(const std::string&)>& record) {
	const ScenarioKind& kind = kScenarios.at(pick.below(kScenarios.size()));
	const std::string setup = std::string("setup ") + kind.name + " " + kind.randomSetup(pick);
	if (record) {
		record(setup);
	}
	Instruments world;
	Sequence sequence;
	std::unique_ptr<Scenario> scenario = build(setup, world, sequence);
	for (uint32_t i = 0; i < steps && keep_going(); ++i) {
		const std::string gesture = sequence.generate(pick);
		if (record) {
			record(gesture);
		}
		sequence.perform(gesture);
	}
}

TEST_GROUP(GestureTests){};

// Seeded random sequences of gestures, each from a random scenario's setup, keep every check the scenario makes after
// each gesture, and freeze nothing. The environment chooses the seeds, the sequences' length, the time between gestures
// and whether to check, or replays a sequence from a file (gestures::Options); gestures.py runs searches with it.
TEST(GestureTests, RandomGesturesKeepEveryCheck) {
	const gestures::Options& o = gestures::options();
	if (o.replay != nullptr) {
		std::ifstream in(o.replay);
		std::string setup;
		std::getline(in, setup);
		Instruments world;
		Sequence sequence;
		std::unique_ptr<Scenario> scenario = build(setup, world, sequence);
		for (std::string line; std::getline(in, line);) {
			if (!line.empty()) {
				sequence.perform(line);
			}
		}
		return;
	}
	for (uint32_t seed = o.seed; seed < o.seed + o.count; ++seed) {
		if (o.searching) {
			std::fputs(("seed " + std::to_string(seed) + "\n").c_str(), stderr);
		}
		std::mt19937 rng(seed);
		Pick pick(rng);
		std::ofstream out;
		if (o.dump != nullptr) {
			out.open(o.dump);
		}
		gestures::runSequence(
		    pick, o.steps, [] { return true; },
		    [&](const std::string& line) {
			    if (o.dump != nullptr) {
				    out << line << '\n' << std::flush;
			    }
		    });
	}
}
