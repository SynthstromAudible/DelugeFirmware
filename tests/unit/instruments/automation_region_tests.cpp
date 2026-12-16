// Automation written over a region of a clip, as the automation editor writes a pad's, and as a gold knob turned on a
// note held in the clip view writes the note's.
#include "CppUTest/TestHarness.h"
#include "firmware_host.h"
#include "gui/ui/ui.h"
#include "gui/views/instrument_clip_view.h"
#include "gui/views/view.h"
#include "hid/led/pad_leds.h"
#include "instruments.h"
#include "model/model_stack.h"
#include "modulation/automation/auto_param.h"
#include "processing/engines/audio_engine.h"
#include <array>
#include <cstdint>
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

	// The delay rate's automation, as the clip plays it.
	[[nodiscard]] ModelStackWithAutoParam* delayRate(std::array<char, MODEL_STACK_MAX_SIZE>& memory) const {
		ModelStackWithTimelineCounter* stack = currentSong->setupModelStackWithCurrentClip(memory.data());
		return stack->addOtherTwoThingsButNoNoteRow(world_.synth, &world_.synth_clip->paramManager)
		    ->getPatchedAutoParamFromId(params::GLOBAL_DELAY_RATE);
	}
	[[nodiscard]] int32_t delayRateAt(int32_t pos) const {
		std::array<char, MODEL_STACK_MAX_SIZE> memory{};
		ModelStackWithAutoParam* lane = delayRate(memory);
		return lane->autoParam->getValuePossiblyAtPos(pos, lane);
	}
	// What's wrong with where the delay rate's nodes are, which must run strictly up the clip's loop: empty if nothing.
	[[nodiscard]] std::string delayRateNodesMisplaced() const {
		std::array<char, MODEL_STACK_MAX_SIZE> memory{};
		ModelStackWithAutoParam* lane = delayRate(memory);
		const int32_t length = lane->getLoopLength();
		std::string wrong;
		for (int32_t i = 0; i < lane->autoParam->nodeCount(); ++i) {
			const int32_t pos = lane->autoParam->nodeAt(i)->pos;
			if (pos < 0 || pos >= length || (i > 0 && pos <= lane->autoParam->nodeAt(i - 1)->pos)) {
				wrong +=
				    "node " + std::to_string(i) + " at " + std::to_string(pos) + " of " + std::to_string(length) + "; ";
			}
		}
		return wrong;
	}

private:
	Instruments& world_;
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
} // namespace

// A row made a step longer than its clip, its audition pad held and the horizontal encoder turned, then a note held on
// it and the gold knobs turned: the note's region runs to the next note round the row's longer loop, so with no other
// note it's the row's whole length, longer than the clip's automation, which loops at the clip's length. It sets the
// whole clip, as a region of the clip's own length does. AutoParam::setValueForRegion() took only a region of exactly
// that length for the whole clip, and a longer one wrapped onto itself, putting the nodes out of order: E433.
TEST(AutomationRegionTests, AKnobTurnedOnANoteOfARowLongerThanItsClipSetsTheWholeClip) {
	Instruments world;
	SynthClipView clip_view(world);
	instrumentClipView.padAction(kDisplayWidth + 1, 5, 127);
	instrumentClipView.horizontalEncoderAction(1);
	instrumentClipView.padAction(kDisplayWidth + 1, 5, 0);
	finishAnimations();
	NoteRow* row = world.synth_clip->getNoteRowOnScreen(5, world.song);
	const int32_t row_length = row != nullptr ? row->loopLengthIfIndependent : 0;
	const int32_t before = clip_view.delayRateAt(12);
	// The note held long enough for the gold knobs to turn its region (View::modEncoderAction_existentParam()).
	instrumentClipView.padAction(1, 5, 127);
	AudioEngine::audioSampleTimer += kEditPadHoldTime + 1;
	instrumentClipView.modEncoderAction(0, 2);
	instrumentClipView.modEncoderAction(1, -2);
	instrumentClipView.padAction(1, 5, 0);

	LONGS_EQUAL(108, row_length);
	STRCMP_EQUAL("", clip_view.delayRateNodesMisplaced().c_str());
	const int32_t after = clip_view.delayRateAt(12);
	CHECK(after != before);
	for (int32_t pos = 0; pos < 96; pos += 12) {
		LONGS_EQUAL(after, clip_view.delayRateAt(pos));
	}
}
