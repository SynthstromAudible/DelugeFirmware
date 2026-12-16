// The arranger view (gui/views/arranger_view.cpp), driven through its pads, buttons and encoders on the tests' song,
// whose synth, kit and audio output each have a row, and its edits undone and redone as the back button does.
#include "CppUTest/TestHarness.h"
#include "firmware_host.h"
#include "gui/ui/ui.h"
#include "gui/views/arranger_view.h"
#include "gui/views/view.h"
#include "hid/button.h"
#include "hid/buttons.h"
#include "hid/led/pad_leds.h"
#include "instruments.h"
#include "model/clip/clip.h"
#include "model/clip/clip_instance.h"
#include "model/song/song.h"
#include "processing/engines/audio_engine.h"
#include <string>

namespace {
namespace button = deluge::hid::button;

void press(deluge::hid::Button b) {
	Buttons::buttonAction(b, true, false);
}
void release(deluge::hid::Button b) {
	Buttons::buttonAction(b, false, false);
}
// The grid's animations, which the pads' driver runs on its timer: a scroll moves a column a frame. Nothing else is
// done until they end.
void finishAnimations() {
	while (isUIModeActive(UI_MODE_HORIZONTAL_SCROLL)) {
		PadLEDs::horizontal::renderScroll();
	}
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

// The arranger shown on the tests' song, a column zoom ticks wide, scrolled to the arrangement's start, as the song
// button opens it from the session. The synth's clip is the one last entered, as a song has once one has been. No
// instance has been pressed yet, which a new instance's clip would follow (ArrangerView::createClipInstance()).
class Arranger {
public:
	Arranger(Instruments& world, int32_t zoom) : world_(world) {
		arrangerView.lastInteractedOutputIndex = 0;
		arrangerView.lastInteractedPos = -1;
		arrangerView.lastInteractedSection = 0;
		arrangerView.lastInteractedClipInstance = nullptr;
		arrangerView.lastInteractedArrangementPos = -1;
		world.song->xZoom[NAVIGATION_ARRANGEMENT] = zoom;
		world.song->xScroll[NAVIGATION_ARRANGEMENT] = 0;
		world.song->lastClipInstanceEnteredStartPos = 0;
		world.song->setCurrentClip(world.synth_clip);
		deluge::gui::setRootUILowLevel(&arrangerView);
		arrangerView.opened();
	}
	~Arranger() {
		currentUIMode = UI_MODE_NONE;
		view.setActiveModControllableTimelineCounter(nullptr);
		world_.song->setCurrentClip(nullptr);
		firmware_host::showNoUI();
	}
	Arranger(const Arranger&) = delete;
	Arranger& operator=(const Arranger&) = delete;
	Arranger(Arranger&&) = delete;
	Arranger& operator=(Arranger&&) = delete;

	// An instance of the clip on its output's row, from pos for length ticks.
	static void place(Clip* clip, int32_t pos, int32_t length) {
		const int32_t i = clip->output->clipInstances.insertAtKey(pos);
		ClipInstance* instance = clip->output->clipInstances.getElement(i);
		CHECK(instance != nullptr);
		instance->length = length;
		instance->clip = clip;
	}
	// The row showing the output.
	static int32_t rowOf(const Output* output) {
		for (int32_t y = 0; y < kDisplayHeight; ++y) {
			if (arrangerView.outputsOnScreen[y] == output) {
				return y;
			}
		}
		FAIL("the output has no row on screen");
		return -1;
	}
	static void tap(int32_t x, int32_t y) {
		arrangerView.padAction(x, y, 127);
		arrangerView.padAction(x, y, 0);
	}
	// The output's instances in their order, each as its position and length.
	static std::string instances(Output* output) {
		std::string s;
		for (int32_t i = 0; i < output->clipInstances.getNumElements(); ++i) {
			const ClipInstance* instance = output->clipInstances.getElement(i);
			s += (s.empty() ? "" : " ") + std::to_string(instance->pos) + "+" + std::to_string(instance->length);
		}
		return s;
	}

private:
	Instruments& world_;
};
} // namespace

TEST_GROUP(ArrangerViewTests){};

// Time inserted at the arranger's start, by shift and the horizontal encoder, moves every instance from there right,
// and an undo moves each back where it was, and a redo right again. Two instances on a row starting closer together
// than the time inserted stay in order through both: the undo moved the later one back first, before the earlier one,
// which it then looked for by a search their disorder misled, leaving them out of order and stopping there.
TEST(ArrangerViewTests, UndoingInsertedTimeMovesEachInstanceBack) {
	Instruments world;
	Arranger arranger(world, 48);
	Arranger::place(world.synth_clip, 0, 24);
	Arranger::place(world.synth_clip, 24, 96);
	Arranger::place(world.kit_clip, 96, 96);

	press(button::SHIFT);
	arrangerView.horizontalEncoderAction(1);
	release(button::SHIFT);
	STRCMP_EQUAL("48+24 72+96", Arranger::instances(world.synth).c_str());
	STRCMP_EQUAL("144+96", Arranger::instances(world.kit).c_str());

	undo();
	STRCMP_EQUAL("0+24 24+96", Arranger::instances(world.synth).c_str());
	STRCMP_EQUAL("96+96", Arranger::instances(world.kit).c_str());

	redo();
	STRCMP_EQUAL("48+24 72+96", Arranger::instances(world.synth).c_str());
	STRCMP_EQUAL("144+96", Arranger::instances(world.kit).c_str());
}

// Shift and an instance pressed clone its clip for that instance alone, a white instance, and the pad's release does
// nothing more. The release did what the pad's last press had left to do: after a tap which deleted an instance, it
// deleted the instance now at that one's index, here another on the row, which no undo brings back, as the clone
// clears the undo history; or, at an index past the row's last instance, it read an instance that isn't there.
TEST(ArrangerViewTests, ShiftAndAnInstancePressedChangeOnlyThatInstance) {
	Instruments world;
	Arranger arranger(world, 48);
	Arranger::place(world.synth_clip, 96, 96);
	Arranger::place(world.synth_clip, 288, 96);
	const int32_t y = Arranger::rowOf(world.synth);

	// A tap on an empty pad makes an instance, and a tap on an instance's first pad deletes it.
	Arranger::tap(0, y);
	STRCMP_EQUAL("0+96 96+96 288+96", Arranger::instances(world.synth).c_str());
	Arranger::tap(0, y);
	STRCMP_EQUAL("96+96 288+96", Arranger::instances(world.synth).c_str());

	press(button::SHIFT);
	Arranger::tap(6, y);
	release(button::SHIFT);
	STRCMP_EQUAL("96+96 288+96", Arranger::instances(world.synth).c_str());
	CHECK(world.synth->clipInstances.getElement(0)->clip == world.synth_clip);
	const Clip* white = world.synth->clipInstances.getElement(1)->clip;
	CHECK(white != world.synth_clip);
	CHECK(white->isArrangementOnlyClip());
}

// An instance dragged left past the arrangement's start, by its pad held and the horizontal encoder, scrolls the
// arranger to before the start while the pad's held, and back to the start once it's released. Undoing and redoing
// the drag go back to the start too: they went back to where the drag had scrolled, before the start, and an empty
// pad pressed there made an instance before the arrangement's start.
TEST(ArrangerViewTests, UndoingADragPastTheStartScrollsToTheStart) {
	Instruments world;
	Arranger arranger(world, 12);
	Arranger::place(world.synth_clip, 72, 96);
	const int32_t y = Arranger::rowOf(world.kit);

	arrangerView.padAction(3, y, 127);
	arrangerView.horizontalEncoderAction(-1);
	arrangerView.horizontalEncoderAction(-1);
	CHECK(world.song->xScroll[NAVIGATION_ARRANGEMENT] < 0);
	arrangerView.padAction(3, y, 0);
	LONGS_EQUAL(0, world.song->xScroll[NAVIGATION_ARRANGEMENT]);
	STRCMP_EQUAL("12+96", Arranger::instances(world.kit).c_str());

	undo();
	LONGS_EQUAL(0, world.song->xScroll[NAVIGATION_ARRANGEMENT]);
	redo();
	LONGS_EQUAL(0, world.song->xScroll[NAVIGATION_ARRANGEMENT]);
	STRCMP_EQUAL("12+96", Arranger::instances(world.kit).c_str());

	Arranger::tap(0, Arranger::rowOf(world.synth));
	STRCMP_EQUAL("0+72 72+96", Arranger::instances(world.synth).c_str());
}
