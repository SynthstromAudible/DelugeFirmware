// Scenarios found to freeze or crash the firmware, each with a test of what should happen instead (GESTURE_TESTS.md,
// "Findings"). FREEZE_WITH_ERROR() stops the firmware on a check it fails, showing the check's code; here it fails the
// test which reaches it, naming the code (../firmware/host_services.cpp), and ends the run, so each test is ignored
// until the firmware is fixed: run one with -ri. Once fixed, a test is made a TEST, or moved to its view's tests.
#include "CppUTest/TestHarness.h"
#include "automation_view.h"
#include "controls.h"
#include "firmware_host.h"
#include "gui/ui/ui.h"
#include "gui/views/automation_view.h"
#include "gui/views/instrument_clip_view.h"
#include "gui/views/view.h"
#include "hid/button.h"
#include "instruments.h"
#include "model/clip/instrument_clip.h"
#include "model/model_stack.h"
#include "model/note/note_row.h"
#include "modulation/automation/auto_param.h"
#include <array>
#include <string>

namespace {
// Where a clip's parameter's automation nodes are wrong (nodesMisplacedIn()), read as the editor reads it.
std::string misplacedIn(Clip* clip, params::Kind kind, int32_t id) {
	std::array<char, MODEL_STACK_MAX_SIZE> memory{};
	ModelStackWithTimelineCounter* stack = currentSong->setupModelStackWithCurrentClip(memory.data());
	ModelStackWithAutoParam* param = automationView.getModelStackWithParamForClip(stack, clip, id, kind);
	if (param == nullptr || param->autoParam == nullptr) {
		return "";
	}
	return nodesMisplacedIn(*param->autoParam, param->getLoopLength());
}
// A clip's parameter's value at a position, as its automation plays it.
int32_t valueIn(Clip* clip, params::Kind kind, int32_t id, int32_t pos) {
	std::array<char, MODEL_STACK_MAX_SIZE> memory{};
	ModelStackWithTimelineCounter* stack = currentSong->setupModelStackWithCurrentClip(memory.data());
	ModelStackWithAutoParam* param = automationView.getModelStackWithParamForClip(stack, clip, id, kind);
	return param->autoParam->getValuePossiblyAtPos(pos, param);
}

// The synth's clip in the clip view, 96 ticks long and a step a pad, its gold knobs on delay (mode 3), which a held
// note's region automates rather than locks on the note.
class SynthClipView {
public:
	explicit SynthClipView(Instruments& world) : world_(world) {
		world.synth_clip->loopLength = 96;
		world.synth_clip->yScroll = 0;
		world.song->xZoom[NAVIGATION_CLIP] = 12;
		world.song->xScroll[NAVIGATION_CLIP] = 0;
		*world.synth->getModKnobMode() = 3;
		world.song->setCurrentClip(world.synth_clip);
		deluge::gui::setRootUILowLevel(&instrumentClipView);
		view.setActiveModControllableTimelineCounter(world.synth_clip);
	}
	~SynthClipView() {
		view.setActiveModControllableTimelineCounter(nullptr);
		world_.song->setCurrentClip(nullptr);
		firmware_host::showNoUI();
	}
	SynthClipView(const SynthClipView&) = delete;
	SynthClipView& operator=(const SynthClipView&) = delete;
	SynthClipView(SynthClipView&&) = delete;
	SynthClipView& operator=(SynthClipView&&) = delete;

private:
	Instruments& world_;
};
} // namespace

TEST_GROUP(FreezeTests){};

// Found to freeze ---------------------------------------------------------------------------------------------------

// A row made a step longer than its clip, its audition pad held and the horizontal encoder turned, then a note held on
// it and a gold knob turned: the note's region runs to the next note round the row's longer loop, and is written to
// the clip's automation, which loops at the clip's length. A region longer than
// the clip wraps onto itself, putting nodes out of order: E433 (AutoParam::setValueForRegion() limits where a region
// starts, not its length).
IGNORE_TEST(FreezeTests, AKnobTurnedOnANoteOfARowLongerThanItsClipSetsItsValueInOrder) {
	Instruments world;
	SynthClipView clip_view(world);
	ClipViewPads::rowLength(5, 1);
	NoteRow* row = world.synth_clip->getNoteRowOnScreen(5, world.song);
	const int32_t row_length = row != nullptr ? row->loopLengthIfIndependent : 0;
	const int32_t before = valueIn(world.synth_clip, params::Kind::PATCHED, params::GLOBAL_DELAY_RATE, 12);
	ClipViewPads::turnOnNote(1, 5, 2);

	LONGS_EQUAL(108, row_length);
	CHECK(valueIn(world.synth_clip, params::Kind::PATCHED, params::GLOBAL_DELAY_RATE, 12) != before);
	STRCMP_EQUAL("", misplacedIn(world.synth_clip, params::Kind::PATCHED, params::GLOBAL_DELAY_RATE).c_str());
}

// A clip without notes or automation actions no tick until its loop's end, so its live position is its last
// processed one, 0, plus the ticks played since. Shortened to before that position while recording, the live
// position is past its end until the next tick is actioned; a gold knob turned before then records the 0.2 seconds
// it clears there, leaving nodes past the clip's end: "iiii" (AutoParam::homogenizeRegion()). On the device, the turn
// must come within a tick of the shortening.
IGNORE_TEST(FreezeTests, AKnobRecordedJustAfterAPlayingClipIsShortenedPastThePlayheadRecordsWithinTheClip) {
	Instruments world;
	ParamEditor editor(world, world.synth_clip, params::Kind::PATCHED, params::LOCAL_LPF_FREQ);
	press(button::RECORD);
	release(button::RECORD);
	int32_t shortened = 0;
	{
		Playback playback(world);
		playback.play((136 * kSamplesPerTick) + 100);
		for (int32_t i = 0; i < 6; ++i) {
			shorten(-1);
		}
		shortened = world.synth_clip->loopLength;
		automationView.modEncoderAction(0, 10);
		press(button::RECORD);
		release(button::RECORD);
	}

	LONGS_EQUAL(120, shortened);
	CHECK(editor.automated());
	STRCMP_EQUAL("", editor.nodesMisplaced().c_str());
}

// Automation shifted so its first node is after the clip's start and a node falls on the step a shortening removes:
// to keep the value at the clip's start, the shortening reads it (AutoParam::trimToLength()) at the new length while
// the node past it is still there, interpolating between two nodes no distance apart. That divides by zero, which
// kills the tests with SIGFPE; the device's division gives a wrong value instead.
IGNORE_TEST(FreezeTests, ShorteningAClipWhoseAutomationWasShiftedKeepsItsValueAtTheStart) {
	Instruments world;
	ParamEditor editor(world, world.synth_clip, params::Kind::PATCHED, params::LOCAL_LPF_FREQ);
	longPress(0, 1, 6, 1);
	shiftAuto(-1);
	zoom(1);
	shiftAuto(-1);
	zoom(-1);
	const int32_t at_start = editor.at(0);
	shorten(-1);

	LONGS_EQUAL(180, world.synth_clip->loopLength);
	LONGS_EQUAL(at_start, editor.at(0));
	STRCMP_EQUAL("", editor.nodesMisplaced().c_str());
}

// A drum row's depth route shown in the automation editor, then AFFECT ENTIRE pressed: before the editor chooses one of
// the kit's own parameters, the gold knobs' indicators read the route's value from the kit's parameters, where its id
// is no parameter's index (View::setActiveModControllableTimelineCounter(), ParamSet::getValueForControl()). The
// out-of-bounds read crashes the tests (SIGSEGV); on the device the editor's own choice replaces what it shows at once.
IGNORE_TEST(FreezeTests, AffectEntirePressedOnADrumsDepthRouteReadsOnlyTheKitsParameters) {
	Instruments world;
	world.kit->selectedDrum = world.drum;
	world.kit_clip->affectEntire = false;
	ParamEditor editor(world, world.kit_clip, params::Kind::PATCH_CABLE, lfoToVelocityToVolume());
	press(button::AFFECT_ENTIRE);
	release(button::AFFECT_ENTIRE);

	CHECK(world.kit_clip->affectEntire);
}
