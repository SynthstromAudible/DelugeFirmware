// Seeded random sequences of the gestures a user makes, with checks after every gesture (GESTURE_TESTS.md). The
// engine (gestures.h) knows no view: this file has each view's gestures, the gestures of any view, and the scenarios
// which build a world for a sequence and choose its gestures and checks. A gesture is made of the panel's pads, buttons
// and encoders, and the time between them, given to the firmware as the device gives them (panel.h).
//
// To cover another view, add a function returning its ViewGestures, as automationEditor() and clipView() do, and the
// gestures of the buttons which reach it to anywhere(). To cover another kind of edit, add a Scenario and its line in
// kScenarios: what it builds, which views' gestures it offers, and what it checks after each.
#include "CppUTest/TestHarness.h"
#include "automation_view.h"
#include "controls.h"
#include "firmware_host.h"
#include "gestures.h"
#include "gui/menu_item/stem_export/start.h"
#include "gui/menu_item/submenu.h"
#include "gui/ui/browser/browser.h"
#include "gui/ui/menus.h"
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
#include "modulation/params/param_set.h"
#include "panel.h"
#include "playback/mode/session.h"
#include "playback/playback_handler.h"
#include "storage/flash_storage.h"
#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <memory>
#include <optional>
#include <random>
#include <sstream>
#include <string>
#include <vector>

// The kit's own stem export menu, which menus.h doesn't declare.
namespace deluge::gui {
extern menu_item::Submenu kitGlobalFXStemExportMenu;
} // namespace deluge::gui

using gestures::Args;
using gestures::Gesture;
using gestures::Pick;
using gestures::Sequence;
using gestures::ViewGestures;

namespace {
// What the gestures act on: the song, and the clip a scenario edits, nullptr for the arrangement.
struct Stage {
	Instruments& world;
	Clip* clip = nullptr;
};

using panel::Encoder;

// Long enough for a held pad to count as held, for the gold knobs to turn its step (kEditPadHoldTime, 80 ms), and past
// a short press (kShortPressTime, 500 ms).
constexpr uint32_t kHoldMs = 100;
constexpr uint32_t kLongHoldMs = 550;
// The time a tick takes at the Instruments' tempo, in milliseconds.
constexpr uint32_t kMsPerTick = kSamplesPerTick / 44;

// Whether playback is going on, as the play button starts and stops it.
[[nodiscard]] bool playing() {
	return playbackHandler.isEitherClockActive();
}

// A button held while others are worked, then let go.
void holding(deluge::hid::Button b, const std::function<void()>& meanwhile) {
	panel::button(b, true);
	meanwhile();
	panel::button(b, false);
}
// A pad held while others are worked, then let go.
void holdingPad(int32_t x, int32_t y, const std::function<void()>& meanwhile) {
	panel::pad(x, y, true);
	meanwhile();
	panel::pad(x, y, false);
}
// The press of the gold knob of index 0 or 1.
deluge::hid::Button goldPress(int32_t knob) {
	return knob == 0 ? button::MOD_ENCODER_0 : button::MOD_ENCODER_1;
}

// Where a scenario's inputs are written: to the trace, each under its gesture, and to the file DELUGE_GESTURES_SCRIPT
// names, as a UI script of the next branch's (GESTURE_TESTS.md, "Physical inputs").
std::function<void(const std::string&)> inputLog(const std::string& setup) {
	const char* script = std::getenv("DELUGE_GESTURES_SCRIPT");
	const bool trace = gestures::options().trace >= 1;
	if (script == nullptr && !trace) {
		return {};
	}
	auto out = std::make_shared<std::ofstream>();
	if (script != nullptr) {
		out->open(script);
		*out << "# " << setup << '\n' << std::flush;
	}
	return [out, trace](const std::string& line) {
		if (trace) {
			std::fputs(("    " + line + "\n").c_str(), stderr);
		}
		if (out->is_open()) {
			*out << line << '\n' << std::flush;
		}
	};
}

// The clip view's and the automation view's copied automation, kept to paste into any clip and outliving the world it
// was copied in, which the leak check would count.
void freeCopiedAutomation() {
	for (CopiedParamAutomation* copied :
	     {&instrumentClipView.copiedParamAutomation, &automationView.copiedParamAutomation}) {
		if (copied->nodes != nullptr) {
			delugeDealloc(copied->nodes);
			*copied = {};
		}
	}
}

// Whether a view is in front: the root, with nothing opened over it, as the pads and buttons go to what's in front.
[[nodiscard]] bool showing(const deluge::gui::UI& ui) {
	return deluge::gui::getRootUI() == &ui && getCurrentUI() == &ui;
}

// Gestures of no view: undo and redo, transport, doubling, and the buttons which change view.
std::vector<Gesture> anywhere(Stage& stage) {
	return {
	    // Back undoes the last edit, and shift and back redo it.
	    {.name = "undo",
	     .weight = 2,
	     .make =
	         [](const Args&) {
		         panel::pressButton(button::BACK);
		         panel::settle();
	         }},
	    {.name = "redo",
	     .make =
	         [](const Args&) {
		         holding(button::SHIFT, [] { panel::pressButton(button::BACK); });
		         panel::settle();
	         }},
	    // The play button: playback on the internal clock, of the session or the arrangement as the view shown
	    // decides, or stopped.
	    {.name = "playOrStop", .make = [](const Args&) { panel::pressButton(button::PLAY); }},
	    // Time going by, in milliseconds, during which playback, if it's on, goes on.
	    {.name = "advance",
	     .arity = 1,
	     .choose =
	         [](Pick& pick, Args& a) {
		         a[0] = pick.between(1, static_cast<int32_t>(48 * kMsPerTick));
		         return true;
	         },
	     .make = [](const Args& a) { panel::wait(static_cast<uint32_t>(a[0])); }},
	    {.name = "record",
	     // An audio clip records audio, which the tests don't build.
	     .choose = [&stage](Pick&, Args&) { return stage.clip == nullptr || stage.clip->type != ClipType::AUDIO; },
	     .make = [](const Args&) { panel::pressButton(button::RECORD); }},
	    // Shift and the horizontal encoder pressed: the clip's length doubled, in the automation view or the clip
	    // view.
	    {.name = "double",
	     .choose = [&stage](Pick&, Args&) { return stage.clip == nullptr || stage.clip->loopLength <= 768; },
	     .make =
	         [](const Args&) {
		         holding(button::SHIFT, [] { panel::pressButton(button::X_ENC); });
		         panel::settle();
	         }},
	    {.name = "toggleClipView",
	     .choose = [&stage](Pick&, Args&) { return stage.clip != nullptr && stage.clip->type == ClipType::INSTRUMENT; },
	     .make =
	         [](const Args&) {
		         panel::pressButton(button::CLIP_VIEW);
		         panel::settle();
	         }},
	    {.name = "affectEntire", .make = [](const Args&) { panel::pressButton(button::AFFECT_ENTIRE); }},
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
		                 panel::turn(Encoder::SELECT, a[0]);
		                 panel::settle();
	                 }},
	            {.name = "mSelect",
	             .weight = 3,
	             .make =
	                 [](const Args&) {
		                 // Stem export writes to the card, which isn't built, and waits for it
		                 // (StemExport::exportDrumStems()). Its menus' select starts it from the item they have
		                 // highlighted, so none of them is selected.
		                 if (getCurrentUI() == &soundEditor) {
			                 const MenuItem* item = soundEditor.getCurrentMenuItem();
			                 if (item == &startStemExportMenu || item == &stemExportMenu
			                     || item == &deluge::gui::kitGlobalFXStemExportMenu) {
				                 return;
			                 }
		                 }
		                 panel::pressButton(button::SELECT_ENC);
		                 panel::settle();
	                 }},
	            {.name = "mBack",
	             .weight = 2,
	             .make =
	                 [](const Args&) {
		                 panel::pressButton(button::BACK);
		                 panel::settle();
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
		                 panel::tapPad(a[0], a[1]);
		                 panel::settle();
	                 }},
	            {.name = "mKnob",
	             .arity = 2,
	             .choose =
	                 [](Pick& pick, Args& a) {
		                 a = {pick.below(2), pick.direction()};
		                 return true;
	                 },
	             .make = [](const Args& a) { panel::turn(panel::gold(a[0]), a[1]); }},
	            {.name = "mHorizontal",
	             .arity = 1,
	             .choose = turn,
	             .make =
	                 [](const Args& a) {
		                 panel::turn(Encoder::HORIZONTAL, a[0]);
		                 panel::settle();
	                 }},
	            {.name = "mVertical",
	             .arity = 1,
	             .choose = turn,
	             .make =
	                 [](const Args& a) {
		                 panel::turn(Encoder::VERTICAL, a[0]);
		                 panel::settle();
	                 }},
	        },
	};
}

// Back out of any menus left open, as a user would, before a scenario takes its world down: at once, as no time passes
// once a sequence has ended (panel::end()).
void closeMenus() {
	for (int32_t i = 0; i < 16 && getCurrentUI() != deluge::gui::getRootUI(); ++i) {
		press(button::BACK);
		release(button::BACK);
		finishAnimations();
	}
}

// Playback ended, as the play button ends it, and the automation editor's refresh it leaves due.
void stopPlayback() {
	if (playbackHandler.playbackState != 0) {
		playbackHandler.endPlayback();
	}
	uiTimerManager.unsetTimer(TimerName::DISPLAY_AUTOMATION);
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
	            {.name = "tap",
	             .arity = 2,
	             .weight = 3,
	             .choose = pad,
	             .make = [](const Args& a) { panel::tapPad(a[0], a[1]); }},
	            // A pad held and another pressed, drawing a ramp between them.
	            {.name = "longPress",
	             .arity = 4,
	             .choose =
	                 [](Pick& pick, Args& a) {
		                 a = {pick.below(kDisplayWidth), pick.below(kDisplayHeight), pick.below(kDisplayWidth),
		                      pick.below(kDisplayHeight)};
		                 return true;
	                 },
	             .make = [](const Args& a) { holdingPad(a[0], a[1], [&a] { panel::tapPad(a[2], a[3]); }); }},
	            // A pad held and a gold knob turned: the pad's step set.
	            {.name = "knobOnHeld",
	             .arity = 4,
	             .choose =
	                 [](Pick& pick, Args& a) {
		                 a = {pick.below(kDisplayWidth), pick.below(kDisplayHeight), pick.below(2),
		                      pick.between(-20, 20)};
		                 return true;
	                 },
	             .make =
	                 [](const Args& a) {
		                 holdingPad(a[0], a[1], [&a] {
			                 panel::wait(kHoldMs);
			                 panel::turn(panel::gold(a[2]), a[3]);
		                 });
	                 }},
	            {.name = "knob",
	             .arity = 2,
	             .choose =
	                 [](Pick& pick, Args& a) {
		                 a = {pick.below(2), pick.between(-10, 10)};
		                 return true;
	                 },
	             .make = [](const Args& a) { panel::turn(panel::gold(a[0]), a[1]); }},
	            {.name = "padSelection",
	             .make = [](const Args&) { holding(button::SHIFT, [] { panel::tapPad(0, kPadSelectionPadY); }); }},
	            {.name = "interpolation",
	             .make = [](const Args&) { holding(button::SHIFT, [] { panel::tapPad(0, kInterpolationPadY); }); }},
	            // Shift and the horizontal encoder: the clip a step longer or shorter.
	            {.name = "length",
	             .arity = 1,
	             .choose = direction,
	             .make =
	                 [](const Args& a) {
		                 holding(button::SHIFT, [&a] { panel::turn(Encoder::HORIZONTAL, a[0]); });
		                 panel::settle();
	                 }},
	            // The vertical encoder held and the horizontal turned: the shown parameter's automation shifted a
	            // step.
	            {.name = "shiftAuto",
	             .arity = 1,
	             .choose = direction,
	             .make =
	                 [](const Args& a) { holding(button::Y_ENC, [&a] { panel::turn(Encoder::HORIZONTAL, a[0]); }); }},
	            // The horizontal encoder turned, which scrolls a page a click; held and turned, which zooms.
	            {.name = "scroll",
	             .arity = 1,
	             .choose = direction,
	             .make =
	                 [](const Args& a) {
		                 panel::turn(Encoder::HORIZONTAL, a[0]);
		                 panel::settle();
	                 }},
	            {.name = "zoom",
	             .arity = 1,
	             .choose = direction,
	             .make =
	                 [](const Args& a) {
		                 holding(button::X_ENC, [&a] {
			                 panel::turn(Encoder::HORIZONTAL, a[0]);
			                 panel::settle();
		                 });
	                 }},
	            // Learn and a gold knob pressed copies the shown parameter's automation; with shift too, pastes it;
	            // shift and a gold knob pressed deletes it.
	            {.name = "copy",
	             .make =
	                 [](const Args&) { holding(button::LEARN, [] { panel::pressButton(button::MOD_ENCODER_0); }); }},
	            {.name = "paste",
	             .make =
	                 [](const Args&) {
		                 holding(button::SHIFT,
		                         [] { holding(button::LEARN, [] { panel::pressButton(button::MOD_ENCODER_0); }); });
	                 }},
	            {.name = "delete",
	             .make =
	                 [](const Args&) { holding(button::SHIFT, [] { panel::pressButton(button::MOD_ENCODER_0); }); }},
	            {.name = "select",
	             .arity = 1,
	             .choose = direction,
	             .make = [](const Args& a) { panel::turn(Encoder::SELECT, a[0]); }},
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
		                 panel::pressButton(button::SELECT_ENC);
		                 panel::settle();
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
		                 holding(button::SHIFT, [&a] { panel::tapPad(a[0], a[1]); });
		                 panel::settle();
	                 }},
	            {.name = "cvNote",
	             .arity = 2,
	             .weight = 2,
	             .choose =
	                 [](Pick& pick, Args& a) {
		                 a = {pick.below(kDisplayWidth), pick.below(kDisplayHeight)};
		                 return true;
	                 },
	             .make = [](const Args& a) { panel::tapPad(a[0], a[1]); }},
	            // A note held and both gold knobs turned, which for a parameter a note can't lock automates the note's
	            // region (View::modEncoderAction_existentParam()).
	            {.name = "cvTurnOnNote",
	             .arity = 3,
	             .choose =
	                 [](Pick& pick, Args& a) {
		                 a = {pick.below(kDisplayWidth), pick.below(kDisplayHeight), pick.between(-15, 15)};
		                 return true;
	                 },
	             .make =
	                 [](const Args& a) {
		                 holdingPad(a[0], a[1], [&a] {
			                 panel::wait(kHoldMs);
			                 panel::turn(Encoder::GOLD_LOWER, a[2]);
			                 panel::turn(Encoder::GOLD_UPPER, -a[2]);
		                 });
	                 }},
	            {.name = "cvNudge",
	             .arity = 3,
	             .choose =
	                 [](Pick& pick, Args& a) {
		                 a = {pick.below(kDisplayWidth), pick.below(kDisplayHeight), pick.direction()};
		                 return true;
	                 },
	             .make =
	                 [](const Args& a) {
		                 holdingPad(a[0], a[1],
		                            [&a] { holding(button::X_ENC, [&a] { panel::turn(Encoder::HORIZONTAL, a[2]); }); });
	                 }},
	            {.name = "cvShiftNotes",
	             .arity = 1,
	             .choose = direction,
	             .make =
	                 [](const Args& a) { holding(button::Y_ENC, [&a] { panel::turn(Encoder::HORIZONTAL, a[0]); }); }},
	            // An audition pad held and the horizontal encoder turned: the row a step longer or shorter than its
	            // clip (InstrumentClipView::editNoteRowLength()).
	            {.name = "cvRowLength",
	             .arity = 2,
	             .choose =
	                 [](Pick& pick, Args& a) {
		                 a = {pick.below(kDisplayHeight), pick.direction()};
		                 return true;
	                 },
	             .make =
	                 [](const Args& a) {
		                 holdingPad(kDisplayWidth + 1, a[0], [&a] { panel::turn(Encoder::HORIZONTAL, a[1]); });
		                 panel::settle();
	                 }},
	            {.name = "cvAudition",
	             .arity = 1,
	             .choose =
	                 [](Pick& pick, Args& a) {
		                 a[0] = pick.below(kDisplayHeight);
		                 return true;
	                 },
	             .make = [](const Args& a) { panel::tapPad(kDisplayWidth + 1, a[0]); }},
	            {.name = "cvKnob",
	             .arity = 2,
	             .choose =
	                 [](Pick& pick, Args& a) {
		                 a = {pick.below(2), pick.between(-10, 10)};
		                 return true;
	                 },
	             .make = [](const Args& a) { panel::turn(panel::gold(a[0]), a[1]); }},
	            // A knob mode's button: which parameters the gold knobs turn.
	            {.name = "cvKnobMode",
	             .arity = 1,
	             .choose =
	                 [](Pick& pick, Args& a) {
		                 a[0] = pick.below(8);
		                 return true;
	                 },
	             .make =
	                 [](const Args& a) {
		                 panel::modButton(a[0], true);
		                 panel::modButton(a[0], false);
	                 }},
	            {.name = "cvScroll",
	             .arity = 1,
	             .choose = direction,
	             .make =
	                 [](const Args& a) {
		                 panel::turn(Encoder::HORIZONTAL, a[0]);
		                 panel::settle();
	                 }},
	            {.name = "cvZoom",
	             .arity = 1,
	             .choose = direction,
	             .make =
	                 [](const Args& a) {
		                 holding(button::X_ENC, [&a] {
			                 panel::turn(Encoder::HORIZONTAL, a[0]);
			                 panel::settle();
		                 });
	                 }},
	            {.name = "cvLength",
	             .arity = 1,
	             .choose = direction,
	             .make =
	                 [](const Args& a) {
		                 holding(button::SHIFT, [&a] { panel::turn(Encoder::HORIZONTAL, a[0]); });
		                 panel::settle();
	                 }},
	            {.name = "cvCopy",
	             .arity = 1,
	             .choose = knob,
	             .make = [](const Args& a) { holding(button::LEARN, [&a] { panel::pressButton(goldPress(a[0])); }); }},
	            {.name = "cvPaste",
	             .arity = 1,
	             .choose = knob,
	             .make =
	                 [](const Args& a) {
		                 holding(button::SHIFT,
		                         [&a] { holding(button::LEARN, [&a] { panel::pressButton(goldPress(a[0])); }); });
	                 }},
	            {.name = "cvDeleteAuto",
	             .arity = 1,
	             .choose = knob,
	             .make = [](const Args& a) { holding(button::SHIFT, [&a] { panel::pressButton(goldPress(a[0])); }); }},
	            {.name = "cvAffectEntire",
	             .choose =
	                 [&stage](Pick&, Args&) {
		                 return stage.clip != nullptr && stage.clip->output->type == OutputType::KIT;
	                 },
	             .make = [](const Args&) { panel::pressButton(button::AFFECT_ENTIRE); }},
	        },
	};
}

// A world a sequence starts from, built from its first line, which adds the gestures and checks it needs.
// The device's playback mode is the session's from start-up (deluge.cpp) and never unset; the tests set it only while
// playback runs. A scenario starts from it as the device does, so e.g. an audition pad pressed while stopped, on a clip
// not its output's active one, asks the session whether the output is free rather than reading a null mode.
// The automation view remembers whether it shows the arrangement, which the ways into a clip reset (e.g.
// SessionView::transitionToViewForClip()); a world starts in a view without them, so a sequence that ended in the
// arranger's automation view would leave the next one's clip automation view taken for the arrangement's.
class Scenario {
public:
	virtual ~Scenario() {
		currentPlaybackMode = nullptr;
		automationView.onArrangerView = false;
	}
	Scenario() { currentPlaybackMode = &session; }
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
		// The song's other clips muted, so that play plays the clip edited alone, or the arrangement for the song's
		// parameters.
		for (int32_t i = 0; i < world.song->sessionClips.getNumElements(); ++i) {
			Clip* other = world.song->sessionClips.getClipAtIndex(i);
			other->activeIfNoSolo = other == stage_.clip;
		}

		sequence.addView(menus());
		sequence.addView(automationEditor());
		sequence.addView(clipView(stage_));
		for (Gesture& gesture : anywhere(stage_)) {
			sequence.addAnywhere(std::move(gesture));
		}
		sequence.addAfterEach([this](const std::string& gesture) {
			// The clip button goes back from the clip view to the automation overview: the parameter is opened again.
			if (showing(automationView) && automationView.onAutomationOverview()) {
				panel::tapPad(kLpfPad[0], kLpfPad[1]);
			}
			// The time a person takes before the next gesture, during which playback goes on.
			if (gesture != "advance") {
				panel::wait(gestures::options().gap_ticks * kMsPerTick);
			}
		});
		sequence.addCheck(
		    {.name = "automation nodes misplaced", .wrong = [this] { return editor_->nodesMisplaced(); }});
		sequence.setState([this] { return state(); });
	}
	~AutomationScenario() override {
		panel::end();
		closeMenus();
		if (showing(instrumentClipView)) {
			press(button::CLIP_VIEW);
			release(button::CLIP_VIEW);
			finishAnimations();
		}
		stopPlayback();
		editor_.reset();
		stage_.world.kit_clip->affectEntire = false;
		freeCopiedAutomation();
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
		         playing() ? "playing" : "stopped", playbackHandler.recording != RecordingMode::OFF ? " recording" : "",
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
	SettingFor midi_clock_{playbackHandler.midiOutClockEnabled, false};
	std::optional<ParamEditor> editor_;
};

void pad(int32_t x, int32_t y, bool on) {
	panel::pad(x, y, on);
}
void turnHorizontal(int32_t offset) {
	panel::turn(Encoder::HORIZONTAL, offset);
	panel::settle();
}
void turnVertical(int32_t offset) {
	panel::turn(Encoder::VERTICAL, offset);
	panel::settle();
}

// A gesture's presses and turns, made in order as the device gets them: if the firmware waits for input during one
// (yield()), those after it are given while it waits, as the scheduler goes on handling input meanwhile, and the
// gesture goes on after the last one given. A wait the gesture's own presses don't end, e.g. the grid's for a new
// clip's type, the user ends with back, which cancels it. Those given while it waits take no time, as the firmware is
// in the middle of an earlier one.
void inOrder(const std::vector<std::function<void()>>& steps) {
	size_t next = 0;
	while (next < steps.size()) {
		const size_t current = next++;
		firmware_host::clearInputWhileWaiting();
		for (size_t later = next; later < steps.size(); ++later) {
			firmware_host::giveWhileWaiting([&steps, &next, later] {
				const panel::NoGaps meanwhile;
				steps.at(later)();
				next = later + 1;
			});
		}
		firmware_host::giveWhileWaiting([] {
			const panel::NoGaps meanwhile;
			panel::pressButton(button::BACK);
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
		                 panel::tapPad(a[0], a[1]);
		                 panel::settle();
	                 }},
	            // Held past a short press and let go, which does nothing more than the press did.
	            {.name = "arHold",
	             .arity = 2,
	             .choose = cell,
	             .make = [](const Args& a) { holdingPad(a[0], a[1], [] { panel::wait(kLongHoldMs); }); }},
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
	             .make = [](const Args& a) { holdingPad(a[0], a[1], [&a] { panel::tapPad(a[2], a[1]); }); }},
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
		                 holdingPad(a[0], a[1], [&a] {
			                 for (int32_t i = 0; i < std::abs(a[2]); ++i) {
				                 turnHorizontal(a[2] > 0 ? 1 : -1);
			                 }
		                 });
	                 }},
	            // An instance held and the vertical encoder turned: the instance dragged to another row.
	            {.name = "arDragRow",
	             .arity = 3,
	             .choose =
	                 [](Pick& pick, Args& a) {
		                 a = {pick.below(kDisplayWidth), pick.below(kDisplayHeight), pick.direction()};
		                 return true;
	                 },
	             .make = [](const Args& a) { holdingPad(a[0], a[1], [&a] { turnVertical(a[2]); }); }},
	            // Shift and an instance pressed: its clip cloned for it alone, a white instance.
	            {.name = "arClone",
	             .arity = 2,
	             .choose = cell,
	             .make = [](const Args& a) { holding(button::SHIFT, [&a] { panel::tapPad(a[0], a[1]); }); }},
	            // An instance held and the song button pressed: its clip moved to the session.
	            {.name = "arToSession",
	             .arity = 2,
	             .choose = cell,
	             .make =
	                 [](const Args& a) {
		                 holdingPad(a[0], a[1], [] { panel::pressButton(button::SESSION_VIEW); });
		                 panel::settle();
	                 }},
	            // Shift and the horizontal encoder: time inserted or deleted at the screen's left, while stopped.
	            {.name = "arTime",
	             .arity = 1,
	             .choose = direction,
	             .make = [](const Args& a) { holding(button::SHIFT, [&a] { turnHorizontal(a[0]); }); }},
	            {.name = "arScroll",
	             .arity = 1,
	             .weight = 2,
	             .choose = direction,
	             .make = [](const Args& a) { turnHorizontal(a[0]); }},
	            {.name = "arZoom",
	             .arity = 1,
	             .choose = direction,
	             .make = [](const Args& a) { holding(button::X_ENC, [&a] { turnHorizontal(a[0]); }); }},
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
	             .make = [](const Args& a) { panel::tapPad(kDisplayWidth, a[0]); }},
	            {.name = "arAudition",
	             .arity = 1,
	             .choose =
	                 [](Pick& pick, Args& a) {
		                 a[0] = pick.below(kDisplayHeight);
		                 return true;
	                 },
	             .make = [](const Args& a) { panel::tapPad(kDisplayWidth + 1, a[0]); }},
	            // The clip button: the arranger's automation view, for the song's parameters, whether or not the song
	            // has a current clip.
	            {.name = "arAutomation",
	             .make =
	                 [](const Args&) {
		                 panel::pressButton(button::CLIP_VIEW);
		                 panel::settle();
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
		                 panel::settle();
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
		                 panel::settle();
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
				                          panel::turn(Encoder::SELECT, a[3]);
			                          }
			                          else if (a[2] == 1) {
				                          turnHorizontal(a[3]);
			                          }
			                          else {
				                          turnVertical(a[3]);
			                          }
		                          },
		                          [&] { pad(a[0], a[1], false); }});
		                 panel::settle();
	                 }},
	            // A clip's pad held and the save button pressed, which deletes the clip.
	            {.name = "svDelete",
	             .arity = 2,
	             .choose = anyPad,
	             .make =
	                 [](const Args& a) {
		                 inOrder({[&] { pad(a[0], a[1], true); }, [] { panel::button(button::SAVE, true); },
		                          [] { panel::button(button::SAVE, false); }, [&] { pad(a[0], a[1], false); }});
		                 panel::settle();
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
		                 inOrder({[&] { pad(a[0], a[1], true); }, [&] { panel::button(kinds.at(a[2]), true); },
		                          [&] { panel::button(kinds.at(a[2]), false); }, [&] { pad(a[0], a[1], false); }});
		                 panel::settle();
	                 }},
	            // The song button held while the select encoder turns: the other layout.
	            {.name = "svLayout",
	             .arity = 1,
	             .choose = direction,
	             .make =
	                 [](const Args& a) {
		                 holding(button::SESSION_VIEW, [&a] { panel::turn(Encoder::SELECT, a[0]); });
		                 panel::settle();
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
		                 panel::turn(Encoder::SELECT, a[0]);
		                 panel::settle();
	                 }},
	            {.name = "svKnob",
	             .arity = 2,
	             .choose =
	                 [](Pick& pick, Args& a) {
		                 a = {pick.below(2), pick.direction()};
		                 return true;
	                 },
	             .make = [](const Args& a) { panel::turn(panel::gold(a[0]), a[1]); }},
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

	ArrangerScenario(Instruments& world, Sequence& sequence, std::istringstream& args) : stage_{.world = world} {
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
		// The arranger's last pad pressed, which a new instance's clip follows, as at boot: the arranger keeps it
		// across songs, as it does the instance itself, which a song before this one held.
		arrangerView.lastInteractedOutputIndex = 0;
		arrangerView.lastInteractedPos = -1;
		arrangerView.lastInteractedSection = 0;
		arrangerView.lastInteractedClipInstance = nullptr;
		arrangerView.lastInteractedArrangementPos = -1;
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
			                      panel::pressButton(button::SESSION_VIEW);
			                      panel::settle();
		                      }});
		sequence.addAfterEach([this](const std::string& gesture) {
			// The clip a clip view shows, which the clip view's gestures act on.
			stage_.clip = currentSong->getCurrentClip();
			if (gesture != "advance") {
				panel::wait(gestures::options().gap_ticks * kMsPerTick);
			}
		});
		sequence.addCheck({.name = "clip instances misplaced", .wrong = [this] { return instancesMisplaced(); }});
		sequence.addCheck({.name = "clips misplaced", .wrong = [this] { return clipsMisplaced(); }});
		sequence.addCheck(
		    {.name = "song automation nodes misplaced", .wrong = [this] { return songNodesMisplaced(); }});
		sequence.setState([this] { return state(); });
	}
	~ArrangerScenario() override {
		panel::end();
		closeMenus();
		stopPlayback();
		freeCopiedAutomation();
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

	// What's wrong with where any of the song's parameters' automation nodes are, or empty: they run strictly up the
	// arrangement, which has no end (Song::getLoopLength()). Out of place, they freeze a build with sequentiality
	// tests (E441, E433).
	[[nodiscard]] std::string songNodesMisplaced() const {
		UnpatchedParamSet* params = stage_.world.song->paramManager.getUnpatchedParamSet();
		for (int32_t id = 0; id < params->getNumParams(); ++id) {
			const std::string wrong = nodesMisplacedIn(params->params[id], stage_.world.song->getLoopLength());
			if (!wrong.empty()) {
				return "parameter " + std::to_string(id) + ": " + wrong;
			}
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
		std::string s = std::string("  [") + shown + editing + ", " + (playing() ? "playing" : "stopped")
		                + (playbackHandler.recording != RecordingMode::OFF ? " recording" : "") + current + "]";
		for (Output* output = stage_.world.song->firstOutput; output != nullptr; output = output->next) {
			s += " |";
			for (int32_t i = 0; i < output->clipInstances.getNumElements(); ++i) {
				const ClipInstance* instance = output->clipInstances.getElement(i);
				s += " " + std::to_string(instance->pos) + "+" + std::to_string(instance->length);
			}
		}
		// The song's automated parameters' nodes.
		UnpatchedParamSet* params = stage_.world.song->paramManager.getUnpatchedParamSet();
		for (int32_t id = 0; id < params->getNumParams(); ++id) {
			const AutoParam& automation = params->params[id];
			if (automation.nodeCount() > 0) {
				s += " | song " + std::to_string(id) + ":";
				for (int32_t i = 0; i < automation.nodeCount(); ++i) {
					s += " " + std::to_string(automation.nodeAt(i)->pos);
				}
			}
		}
		return s + "\n";
	}

	Stage stage_;
	SettingFor midi_clock_{playbackHandler.midiOutClockEnabled, false};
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
	panel::begin(inputLog(setup));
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
