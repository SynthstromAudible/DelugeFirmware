// Automation written over a region of a clip, as the automation editor writes a pad's, and as a gold knob turned on a
// note held in a MIDI or CV clip's view writes the note's; and a synth's or kit's parameter a held note can't lock,
// left alone.
#include "CppUTest/TestHarness.h"
#include "firmware_host.h"
#include "gui/ui/ui.h"
#include "gui/views/instrument_clip_view.h"
#include "gui/views/view.h"
#include "hid/button.h"
#include "hid/buttons.h"
#include "hid/led/pad_leds.h"
#include "instruments.h"
#include "model/instrument/midi_instrument.h"
#include "model/model_stack.h"
#include "model/note/note.h"
#include "model/note/note_row.h"
#include "modulation/automation/auto_param.h"
#include "modulation/params/param_set.h"
#include "processing/engines/audio_engine.h"
#include <array>
#include <cstdint>
#include <optional>
#include <string>

TEST_GROUP(AutomationRegionTests){};

// One write sets a region, as the automation editor writes each pad's once
// (AutomationEditorLayoutModControllable::setAutomationParameterValue()). Writing a region whose first pad already has
// a node, and whose end doesn't, inserts a node at its end, which can move the nodes. homogenizeRegion() then set the
// first pad's node where the nodes had been, losing the edit, until it found that node again after the insert (#4615).
// The editor wrote each region twice to get past that. The nodes must move for the test to reach that case: it adds
// nodes until a write moves them.
TEST(AutomationRegionTests, OneWriteSetsARegionWhoseEndNodeMovesTheNodes) {
	constexpr int32_t kStart = 48;
	constexpr int32_t kLength = 3;
	constexpr int32_t kValue = 1 << 28;
	bool moved = false;
	for (int32_t before = 0; before < kStart && !moved; ++before) {
		Instruments world;
		std::array<char, MODEL_STACK_MAX_SIZE> memory{};
		ModelStackWithAutoParam* lane =
		    world.stack(memory)
		        ->addTimelineCounter(world.synth_clip)
		        ->addOtherTwoThingsButNoNoteRow(world.synth, &world.synth_clip->paramManager)
		        ->getPatchedAutoParamFromId(params::LOCAL_PAN);
		AutoParam* pan = lane->autoParam;
		for (int32_t pos = 0; pos < before; ++pos) {
			CHECK(pan->setNodeAtPos(pos, 0, false) >= 0);
		}
		CHECK(pan->setNodeAtPos(kStart, 0, false) >= 0);
		const void* nodes = pan->nodeAt(0);
		pan->setLiveValuePossiblyForRegion(kValue, lane, kStart, kLength);
		moved = pan->nodeAt(0) != nodes;
		LONGS_EQUAL(kValue, pan->getValuePossiblyAtPos(kStart, lane));
		LONGS_EQUAL(kValue, pan->getValuePossiblyAtPos(kStart + kLength - 1, lane));
	}
	CHECK_TEXT(moved, "no write moved the nodes, so the test didn't reach the case it's for");
}

namespace {
// An instrument clip in the clip view, 96 ticks long and a step a pad, whose gold knobs a note held on it turns.
class HeldNoteClipView {
public:
	HeldNoteClipView(Instruments& world, InstrumentClip* clip) : world_(world) {
		clip->loopLength = 96;
		clip->yScroll = 0;
		world.song->xZoom[NAVIGATION_CLIP] = 12;
		world.song->xScroll[NAVIGATION_CLIP] = 0;
		world.song->setCurrentClip(clip);
		deluge::gui::setRootUILowLevel(&instrumentClipView);
		view.setActiveModControllableTimelineCounter(clip);
	}
	~HeldNoteClipView() {
		// A note still held, as when a check failed before its release, would be held into the next test
		if (held_) {
			release();
		}
		view.setActiveModControllableTimelineCounter(nullptr);
		world_.song->setCurrentClip(nullptr);
		firmware_host::showNoUI();
	}
	HeldNoteClipView(const HeldNoteClipView&) = delete;
	HeldNoteClipView& operator=(const HeldNoteClipView&) = delete;
	HeldNoteClipView(HeldNoteClipView&&) = delete;
	HeldNoteClipView& operator=(HeldNoteClipView&&) = delete;

	// The automation of the parameter a gold knob turns, as the clip plays it and the knob's indicator reads it
	// (View::setKnobIndicatorLevel()): no automation if the clip hasn't the parameter.
	[[nodiscard]] static ModelStackWithAutoParam* knob(int32_t which) {
		return view.activeModControllableModelStack.modControllable->getParamFromModEncoder(
		    which, &view.activeModControllableModelStack, false);
	}
	[[nodiscard]] static int32_t knobAt(int32_t which, int32_t pos) {
		ModelStackWithAutoParam* lane = knob(which);
		return lane->autoParam != nullptr ? lane->autoParam->getValuePossiblyAtPos(pos, lane) : 0;
	}
	[[nodiscard]] static bool knobAutomated(int32_t which) {
		ModelStackWithAutoParam* lane = knob(which);
		return lane->autoParam != nullptr && lane->autoParam->isAutomated();
	}
	// What's wrong with where a knob's automation nodes are, which must run strictly up the clip's loop: empty if
	// nothing.
	[[nodiscard]] static std::string knobNodesMisplaced(int32_t which) {
		ModelStackWithAutoParam* lane = knob(which);
		std::string wrong;
		if (lane->autoParam == nullptr) {
			return wrong;
		}
		const int32_t length = lane->getLoopLength();
		for (int32_t i = 0; i < lane->autoParam->nodeCount(); ++i) {
			const int32_t pos = lane->autoParam->nodeAt(i)->pos;
			if (pos < 0 || pos >= length || (i > 0 && pos <= lane->autoParam->nodeAt(i - 1)->pos)) {
				wrong +=
				    "node " + std::to_string(i) + " at " + std::to_string(pos) + " of " + std::to_string(length) + "; ";
			}
		}
		return wrong;
	}

	// A note made at a pad, then held long enough for a knob to turn its region
	// (View::modEncoderAction_existentParam()), until release().
	void holdNote(int32_t x, int32_t y) {
		instrumentClipView.padAction(x, y, 127);
		AudioEngine::audioSampleTimer += kEditPadHoldTime + 1;
		held_ = {x, y};
	}
	void release() {
		instrumentClipView.padAction(held_->at(0), held_->at(1), 0);
		held_.reset();
	}

private:
	Instruments& world_;
	std::optional<std::array<int32_t, 2>> held_;
};

// The grid's animations, which the pads' driver runs on its timer, ended (PadLEDs::horizontal::renderScroll(),
// PadLEDs::renderZoom()).
void finishAnimations() {
	while (isUIModeActive(UI_MODE_HORIZONTAL_SCROLL)) {
		PadLEDs::horizontal::renderScroll();
	}
	if (isUIModeActive(UI_MODE_HORIZONTAL_ZOOM)) {
		AudioEngine::audioSampleTimer += kSampleRate;
		PadLEDs::renderZoom();
	}
}

// What a held note's gold knob turn on a parameter it can't lock leaves: the parameter's value at each step of the
// clip, and whether it's automated, on both knobs.
struct KnobsLeft {
	std::array<std::array<int32_t, 8>, 2> values{};
	std::array<bool, 2> automated{};
	static KnobsLeft now() {
		KnobsLeft left;
		for (int32_t which = 0; which < 2; ++which) {
			for (int32_t step = 0; step < 8; ++step) {
				left.values.at(which).at(step) = HeldNoteClipView::knobAt(which, step * 12);
			}
			left.automated.at(which) = HeldNoteClipView::knobAutomated(which);
		}
		return left;
	}
};
// A MIDI clip whose first two gold knobs send CCs 74 and 71.
InstrumentClip* midiClipWithKnobs(Instruments& world) {
	InstrumentClip* clip = world.addMidiClip();
	auto* midi = static_cast<MIDIInstrument*>(clip->output);
	*midi->getModKnobMode() = 0;
	midi->modKnobCCAssignments.at(0) = 74;
	midi->modKnobCCAssignments.at(1) = 71;
	return clip;
}

// The first gold knob's parameter automated at just one step, changed, and every other step left as it was, within
// tolerance.
void checkJustStep(const KnobsLeft& before, int32_t step, int32_t tolerance = 0) {
	const KnobsLeft after = KnobsLeft::now();
	CHECK(after.automated.at(0));
	for (int32_t other = 0; other < 8; ++other) {
		if (other == step) {
			CHECK(after.values.at(0).at(other) != before.values.at(0).at(other));
		}
		else {
			const int32_t was = before.values.at(0).at(other);
			const int32_t is = after.values.at(0).at(other);
			CHECK_TEXT(is >= was - tolerance && is <= was + tolerance,
			           ("step " + std::to_string(other) + " was " + std::to_string(was) + ", is " + std::to_string(is))
			               .c_str());
		}
	}
}

// The first gold knob's parameter at each tick of the clip, 96 ticks long.
using KnobTicks = std::array<int32_t, 96>;
KnobTicks knobTicks() {
	KnobTicks ticks{};
	for (int32_t pos = 0; pos < 96; ++pos) {
		ticks.at(pos) = HeldNoteClipView::knobAt(0, pos);
	}
	return ticks;
}

// The first gold knob's parameter automated over just the ticks from start up to end, changed at each, and every
// other tick left as it was. An end past the clip's 96 ticks wraps round to its start.
void checkJustTicks(const KnobTicks& before, int32_t start, int32_t end) {
	CHECK(HeldNoteClipView::knobAutomated(0));
	const KnobTicks after = knobTicks();
	for (int32_t pos = 0; pos < 96; ++pos) {
		const bool inside = (pos >= start && pos < end) || pos + 96 < end;
		CHECK_TEXT(inside == (after.at(pos) != before.at(pos)),
		           ("tick " + std::to_string(pos) + (inside ? " left as it was" : " changed")).c_str());
	}
}

// The first gold knob's parameter automated over the whole clip, at one value at every tick, changed from what it was
// at the first, and its clip value left as it was: a region edit sets automation, never the clip value.
void checkWholeClipAutomated(const KnobTicks& before, int32_t clipValueBefore) {
	CHECK(HeldNoteClipView::knobAutomated(0));
	LONGS_EQUAL(clipValueBefore, HeldNoteClipView::knob(0)->autoParam->getClipValue());
	const KnobTicks after = knobTicks();
	CHECK(after.at(0) != before.at(0));
	for (int32_t pos = 0; pos < 96; ++pos) {
		LONGS_EQUAL(after.at(0), after.at(pos));
	}
}

// A button pressed and released on the panel.
void press(deluge::hid::Button b) {
	Buttons::buttonAction(b, true, false);
}
void release(deluge::hid::Button b) {
	Buttons::buttonAction(b, false, false);
}

// The synth's delay rate, as its clip plays it.
struct DelayRate {
	std::array<char, MODEL_STACK_MAX_SIZE> memory{};
	ModelStackWithAutoParam* lane;
	explicit DelayRate(Instruments& world)
	    : lane(currentSong->setupModelStackWithCurrentClip(memory.data())
	               ->addOtherTwoThingsButNoNoteRow(world.synth, &world.synth_clip->paramManager)
	               ->getPatchedAutoParamFromId(params::GLOBAL_DELAY_RATE)) {}
	[[nodiscard]] int32_t at(int32_t step) const { return lane->autoParam->getValuePossiblyAtPos(step * 12, lane); }
};
} // namespace

// A row made a step longer than its clip, its audition pad held and the horizontal encoder turned, then the clip view
// zoomed out until a pad's step is the row's whole length, a note made there as long as the step and held, and the
// gold knobs turned: the note is longer than the clip's automation, which loops at the clip's length. It automates the
// whole clip, as a note of the clip's own length does, leaving the clip value as it was. AutoParam::setValueForRegion()
// took only a region of exactly that length for the whole clip, and a longer one wrapped onto itself, putting the nodes
// out of order: E433. The synth's delay, a parameter a note can't lock, which a held note's knob automates over the
// note.
TEST(AutomationRegionTests, AKnobTurnedOnANoteOfARowLongerThanItsClipAutomatesTheWholeClip) {
	Instruments world;
	*world.synth->getModKnobMode() = 3;
	HeldNoteClipView clip_view(world, world.synth_clip);
	instrumentClipView.padAction(kDisplayWidth + 1, 5, 127);
	instrumentClipView.horizontalEncoderAction(1);
	instrumentClipView.padAction(kDisplayWidth + 1, 5, 0);
	finishAnimations();
	NoteRow* row = world.synth_clip->getNoteRowOnScreen(5, world.song);
	const int32_t row_length = row != nullptr ? row->loopLengthIfIndependent : 0;
	world.song->xZoom[NAVIGATION_CLIP] = 192;
	const int32_t before = HeldNoteClipView::knobAt(0, 12);
	const int32_t clip_value = HeldNoteClipView::knob(0)->autoParam->getClipValue();
	clip_view.holdNote(0, 5);
	instrumentClipView.modEncoderAction(0, 2);
	instrumentClipView.modEncoderAction(1, -2);
	clip_view.release();

	LONGS_EQUAL(108, row_length);
	STRCMP_EQUAL("", HeldNoteClipView::knobNodesMisplaced(0).c_str());
	STRCMP_EQUAL("", HeldNoteClipView::knobNodesMisplaced(1).c_str());
	const int32_t after = HeldNoteClipView::knobAt(0, 12);
	CHECK(after != before);
	for (int32_t pos = 0; pos < 96; pos += 12) {
		LONGS_EQUAL(after, HeldNoteClipView::knobAt(0, pos));
	}
	CHECK(HeldNoteClipView::knobAutomated(0));
	LONGS_EQUAL(clip_value, HeldNoteClipView::knob(0)->autoParam->getClipValue());
}

// A gold knob turned on a held note, for a synth's parameter a note can't lock (here the delay's, a global parameter),
// automates it over just the note, from its start to its end. The knob edited the region from the note to the next
// note in its row: alone in its row, round the row to itself, the whole clip, so the knob set the parameter's value for
// the clip and left it unautomated, though the knob's popup said it automated it.
TEST(AutomationRegionTests, AHeldNotesKnobAutomatesJustTheNote) {
	Instruments world;
	*world.synth->getModKnobMode() = 3;
	HeldNoteClipView clip_view(world, world.synth_clip);
	const KnobTicks before = knobTicks();
	clip_view.holdNote(1, 5);
	instrumentClipView.modEncoderAction(0, 2);
	clip_view.release();
	checkJustTicks(before, 12, 24);
}

// The same for a kit with AFFECT ENTIRE on, whose gold knobs turn the kit's own parameters, which no note takes a lock
// of.
TEST(AutomationRegionTests, AHeldNotesKnobAutomatesJustTheNoteOfAKitWithAffectEntire) {
	Instruments world;
	*world.kit->getModKnobMode() = 3;
	world.kit_clip->affectEntire = true;
	HeldNoteClipView clip_view(world, world.kit_clip);
	const KnobTicks before = knobTicks();
	clip_view.holdNote(1, 0);
	instrumentClipView.modEncoderAction(0, 2);
	clip_view.release();
	checkJustTicks(before, 12, 24);
	world.kit_clip->affectEntire = false;
}

// The same for a MIDI-learned knob.
TEST(AutomationRegionTests, AHeldNotesLearnedKnobAutomatesJustTheNote) {
	Instruments world;
	world.learn(*world.synth, 21, params::GLOBAL_DELAY_RATE);
	HeldNoteClipView clip_view(world, world.synth_clip);
	const DelayRate rate(world);
	const int32_t before = rate.at(0);
	clip_view.holdNote(1, 5);
	world.cc(21, 100);
	clip_view.release();
	CHECK(rate.lane->autoParam->isAutomated());
	CHECK(rate.at(1) != before);
	for (int32_t step : {0, 2, 3, 4, 5, 6, 7}) {
		LONGS_EQUAL(before, rate.at(step));
	}
}

// The same for a MIDI clip's CC, a MIDI clip's notes taking no locks.
TEST(AutomationRegionTests, AHeldNotesKnobAutomatesJustTheNoteOfAMidiClip) {
	Instruments world;
	InstrumentClip* clip = midiClipWithKnobs(world);
	HeldNoteClipView clip_view(world, clip);
	const KnobTicks before = knobTicks();
	clip_view.holdNote(1, 5);
	instrumentClipView.modEncoderAction(0, 2);
	clip_view.release();
	checkJustTicks(before, 12, 24);
}

// The same with a later note in the row: the steps up to it, which the knob edited too, are left as they were.
TEST(AutomationRegionTests, AHeldNotesKnobLeavesTheStepsUpToTheNextNote) {
	Instruments world;
	*world.synth->getModKnobMode() = 3;
	HeldNoteClipView clip_view(world, world.synth_clip);
	clip_view.holdNote(4, 5);
	clip_view.release();
	const KnobTicks before = knobTicks();
	clip_view.holdNote(1, 5);
	instrumentClipView.modEncoderAction(0, 2);
	clip_view.release();
	checkJustTicks(before, 12, 24);
}

// A note shorter than its pad's step, which starts in it after the step's start, held and a gold knob turned: the
// parameter is automated from the note's start to its end, not over the step.
TEST(AutomationRegionTests, AHeldNotesKnobAutomatesANoteShorterThanItsStep) {
	Instruments world;
	*world.synth->getModKnobMode() = 3;
	HeldNoteClipView clip_view(world, world.synth_clip);
	// Made zoomed in, a step a pad of 3 ticks: the note runs from tick 15 to 18
	world.song->xZoom[NAVIGATION_CLIP] = 3;
	clip_view.holdNote(5, 5);
	clip_view.release();
	world.song->xZoom[NAVIGATION_CLIP] = 12;
	const KnobTicks before = knobTicks();
	clip_view.holdNote(1, 5);
	instrumentClipView.modEncoderAction(0, 2);
	clip_view.release();
	checkJustTicks(before, 15, 18);
}

// A pad showing several notes (a blurred square) held and a gold knob turned: the parameter is automated from the
// leftmost note's start to the rightmost note's end.
TEST(AutomationRegionTests, AHeldBlurredSquaresKnobAutomatesFromItsFirstNoteToItsLastNotesEnd) {
	Instruments world;
	*world.synth->getModKnobMode() = 3;
	HeldNoteClipView clip_view(world, world.synth_clip);
	// Made zoomed in, a step a pad of 3 ticks: notes from tick 15 to 18 and from 18 to 21, both in the step from 12
	world.song->xZoom[NAVIGATION_CLIP] = 3;
	clip_view.holdNote(5, 5);
	clip_view.release();
	clip_view.holdNote(6, 5);
	clip_view.release();
	world.song->xZoom[NAVIGATION_CLIP] = 12;
	const KnobTicks before = knobTicks();
	clip_view.holdNote(1, 5);
	instrumentClipView.modEncoderAction(0, 2);
	clip_view.release();
	checkJustTicks(before, 15, 21);
}

// A held note lengthened over the next steps, by pressing a later pad in its row, then a gold knob turned: the
// parameter is automated over the note's new length.
TEST(AutomationRegionTests, AHeldNotesKnobAutomatesTheNoteItLengthened) {
	Instruments world;
	InstrumentClip* clip = midiClipWithKnobs(world);
	HeldNoteClipView clip_view(world, clip);
	const KnobTicks before = knobTicks();
	clip_view.holdNote(1, 5);
	instrumentClipView.padAction(3, 5, 127);
	instrumentClipView.padAction(3, 5, 0);
	instrumentClipView.modEncoderAction(0, 2);
	clip_view.release();
	checkJustTicks(before, 12, 48);
}

// A held note nudged a tick later, with the horizontal encoder held down and turned, then a gold knob turned: the
// parameter is automated over the note where it's moved to.
TEST(AutomationRegionTests, AHeldNotesKnobAutomatesTheNoteItNudged) {
	Instruments world;
	*world.synth->getModKnobMode() = 3;
	HeldNoteClipView clip_view(world, world.synth_clip);
	const KnobTicks before = knobTicks();
	clip_view.holdNote(1, 5);
	press(deluge::hid::button::X_ENC);
	instrumentClipView.horizontalEncoderAction(1);
	release(deluge::hid::button::X_ENC);
	instrumentClipView.modEncoderAction(0, 2);
	clip_view.release();
	checkJustTicks(before, 13, 25);
}

// A pad showing several notes (a blurred square) held, the note at its start nudged a tick earlier, out of the
// square, then a gold knob turned: the parameter is automated from the nudged note's new start to the rightmost note's
// end. A nudge set the region over just the nudged note.
TEST(AutomationRegionTests, AHeldBlurredSquaresKnobAutomatesItsNotesAfterItsFirstIsNudgedOutOfIt) {
	Instruments world;
	*world.synth->getModKnobMode() = 3;
	HeldNoteClipView clip_view(world, world.synth_clip);
	// Made zoomed in, a step a pad of 3 ticks: notes from tick 12 to 15 and from 18 to 21, both in the step from 12
	world.song->xZoom[NAVIGATION_CLIP] = 3;
	clip_view.holdNote(4, 5);
	clip_view.release();
	clip_view.holdNote(6, 5);
	clip_view.release();
	world.song->xZoom[NAVIGATION_CLIP] = 12;
	const KnobTicks before = knobTicks();
	clip_view.holdNote(1, 5);
	press(deluge::hid::button::X_ENC);
	instrumentClipView.horizontalEncoderAction(-1);
	release(deluge::hid::button::X_ENC);
	instrumentClipView.modEncoderAction(0, 2);
	clip_view.release();
	checkJustTicks(before, 11, 21);
}

// A blurred square held and nudged when no note starts at the square's start, so no note moves, then a gold knob
// turned: the parameter is still automated from the leftmost note's start to the rightmost note's end. The nudge found
// no note where it would have moved one to and dropped the region, so the knob set the parameter for the whole clip.
TEST(AutomationRegionTests, AHeldBlurredSquaresKnobAutomatesItsNotesAfterANudgeMovesNone) {
	Instruments world;
	*world.synth->getModKnobMode() = 3;
	HeldNoteClipView clip_view(world, world.synth_clip);
	// Made zoomed in, a step a pad of 3 ticks: notes from tick 15 to 18 and from 18 to 21, both in the step from 12
	world.song->xZoom[NAVIGATION_CLIP] = 3;
	clip_view.holdNote(5, 5);
	clip_view.release();
	clip_view.holdNote(6, 5);
	clip_view.release();
	world.song->xZoom[NAVIGATION_CLIP] = 12;
	const KnobTicks before = knobTicks();
	clip_view.holdNote(1, 5);
	press(deluge::hid::button::X_ENC);
	instrumentClipView.horizontalEncoderAction(1);
	release(deluge::hid::button::X_ENC);
	instrumentClipView.modEncoderAction(0, 2);
	clip_view.release();
	checkJustTicks(before, 15, 21);
}

// A held note which runs past the loop's end, round to its start, and a gold knob turned: the parameter is automated
// over all of the note, round to the loop's start too. The region stopped at the loop's end.
TEST(AutomationRegionTests, AHeldNotesKnobAutomatesANoteWrappingRoundTheLoop) {
	Instruments world;
	*world.synth->getModKnobMode() = 3;
	HeldNoteClipView clip_view(world, world.synth_clip);
	clip_view.holdNote(7, 5);
	clip_view.release();
	NoteRow* row = world.synth_clip->getNoteRowOnScreen(5, world.song);
	CHECK(row != nullptr && row->notes.getNumElements() == 1);
	row->notes.getElement(0)->setLength(24); // From tick 84, round to tick 12
	const KnobTicks before = knobTicks();
	clip_view.holdNote(7, 5);
	instrumentClipView.modEncoderAction(0, 2);
	clip_view.release();
	checkJustTicks(before, 84, 108);
}

// A held note on a row longer than its clip, which runs past the clip's end but not round its row, and a gold knob
// turned: the clip's automation is automated up to the clip's end, and not round to its start, where the clip plays
// while the row plays on past the note.
TEST(AutomationRegionTests, AHeldNotesKnobStopsAtTheEndOfAClipShorterThanItsRow) {
	Instruments world;
	*world.synth->getModKnobMode() = 3;
	HeldNoteClipView clip_view(world, world.synth_clip);
	instrumentClipView.padAction(kDisplayWidth + 1, 5, 127);
	instrumentClipView.horizontalEncoderAction(1);
	instrumentClipView.padAction(kDisplayWidth + 1, 5, 0);
	finishAnimations();
	world.song->xScroll[NAVIGATION_CLIP] = 0;
	clip_view.holdNote(7, 5);
	clip_view.release();
	NoteRow* row = world.synth_clip->getNoteRowOnScreen(5, world.song);
	CHECK(row != nullptr && row->loopLengthIfIndependent == 108 && row->notes.getNumElements() == 1);
	row->notes.getElement(0)->setLength(24); // From tick 84 to the row's end, at 108
	const KnobTicks before = knobTicks();
	clip_view.holdNote(7, 5);
	instrumentClipView.modEncoderAction(0, 2);
	clip_view.release();
	checkJustTicks(before, 84, 96);
}

// A held note as long as the clip, from its start, and a gold knob turned: the parameter is automated over the whole
// clip, and its clip value left as it was. A region covering the whole loop set the clip value instead, deleting the
// automation, as if the knob had been turned with no note held.
TEST(AutomationRegionTests, AHeldNotesKnobAutomatesANoteAsLongAsTheClip) {
	Instruments world;
	*world.synth->getModKnobMode() = 3;
	HeldNoteClipView clip_view(world, world.synth_clip);
	clip_view.holdNote(0, 5);
	clip_view.release();
	NoteRow* row = world.synth_clip->getNoteRowOnScreen(5, world.song);
	CHECK(row != nullptr && row->notes.getNumElements() == 1);
	row->notes.getElement(0)->setLength(96);
	const KnobTicks before = knobTicks();
	const int32_t clip_value = HeldNoteClipView::knob(0)->autoParam->getClipValue();
	clip_view.holdNote(0, 5);
	instrumentClipView.modEncoderAction(0, 2);
	clip_view.release();
	checkWholeClipAutomated(before, clip_value);
}

// The same for a note as long as the clip from a later step, running round the loop's end back to where it starts.
TEST(AutomationRegionTests, AHeldNotesKnobAutomatesANoteAsLongAsTheClipFromALaterStep) {
	Instruments world;
	*world.synth->getModKnobMode() = 3;
	HeldNoteClipView clip_view(world, world.synth_clip);
	clip_view.holdNote(1, 5);
	clip_view.release();
	NoteRow* row = world.synth_clip->getNoteRowOnScreen(5, world.song);
	CHECK(row != nullptr && row->notes.getNumElements() == 1);
	row->notes.getElement(0)->setLength(96);
	const KnobTicks before = knobTicks();
	const int32_t clip_value = HeldNoteClipView::knob(0)->autoParam->getClipValue();
	clip_view.holdNote(1, 5);
	instrumentClipView.modEncoderAction(0, 2);
	clip_view.release();
	checkWholeClipAutomated(before, clip_value);
}

// Expression (MPE Y) recorded on a held note as long as the clip: the row's expression is automated over the whole
// loop. It was set as the row's value, unautomated.
TEST(AutomationRegionTests, ExpressionRecordedOnAHeldNoteAsLongAsTheClipIsAutomated) {
	Instruments world;
	HeldNoteClipView clip_view(world, world.synth_clip);
	clip_view.holdNote(0, 5);
	clip_view.release();
	NoteRow* row = world.synth_clip->getNoteRowOnScreen(5, world.song);
	CHECK(row != nullptr && row->notes.getNumElements() == 1);
	row->notes.getElement(0)->setLength(96);
	clip_view.holdNote(0, 5);
	std::array<char, MODEL_STACK_MAX_SIZE> memory{};
	ModelStackWithNoteRow* stack = currentSong->setupModelStackWithCurrentClip(memory.data())->addNoteRow(row->y, row);
	constexpr int32_t kValue = 1 << 28;
	CHECK(row->recordPolyphonicExpressionEvent(stack, kValue, 1, false));
	ExpressionParamSet* expression = row->paramManager.getExpressionParamSet();
	CHECK(expression != nullptr);
	AutoParam& y = expression->params[1];
	CHECK(y.isAutomated());
	ModelStackWithAutoParam* lane = stack->addOtherTwoThingsAutomaticallyGivenNoteRow()->addParam(
	    expression, row->paramManager.getExpressionParamSetSummary(), 1, &y);
	for (int32_t pos = 0; pos < 96; pos += 12) {
		LONGS_EQUAL(kValue, y.getValuePossiblyAtPos(pos, lane));
	}
}

// A note placed alone in a kit's row, whose expression is automated, clears the row's expression, as a note placed
// clears it up to the next note, leaving it unautomated rather than automated at 0 the whole way round.
TEST(AutomationRegionTests, ANotePlacedAloneInItsRowClearsItsExpression) {
	Instruments world;
	HeldNoteClipView clip_view(world, world.kit_clip);
	NoteRow* row = world.kit_clip->getNoteRowOnScreen(0, world.song);
	CHECK(row != nullptr && row->notes.getNumElements() == 0);
	CHECK(row->paramManager.ensureExpressionParamSetExists(true));
	AutoParam& y = row->paramManager.getExpressionParamSet()->params[1];
	CHECK(y.setNodeAtPos(0, 1 << 28, false) >= 0);
	clip_view.holdNote(1, 0);
	clip_view.release();
	LONGS_EQUAL(1, row->notes.getNumElements());
	CHECK_FALSE(y.isAutomated());
}

// A held note's knob turned in automation which ramps across the note leaves the ramps either side as they were, as a
// pad pressed in the automation view does (ParamCollection::setStepValue()): the nodes beside the note are written
// again with their interpolation. Without them, the ramp into the note ran to the note's new value. The ramp after the
// note runs again from a node at the note's end, so its values can round differently, by 1.
TEST(AutomationRegionTests, AHeldNotesKnobKeepsTheRampsBesideTheNote) {
	Instruments world;
	*world.synth->getModKnobMode() = 3;
	HeldNoteClipView clip_view(world, world.synth_clip);
	// Another note in the row, so the region the knob edited before notes ended at it rather than covering the clip
	clip_view.holdNote(6, 5);
	clip_view.release();
	AutoParam* ramp = HeldNoteClipView::knob(0)->autoParam;
	CHECK(ramp->setNodeAtPos(0, 0, true) >= 0);
	CHECK(ramp->setNodeAtPos(60, 1 << 29, true) >= 0);
	const KnobsLeft before = KnobsLeft::now();
	CHECK(before.values.at(0).at(1) != before.values.at(0).at(0));
	clip_view.holdNote(2, 5);
	instrumentClipView.modEncoderAction(0, 2);
	clip_view.release();
	checkJustStep(before, 2, 1);
}
