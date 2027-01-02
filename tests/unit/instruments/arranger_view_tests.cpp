// The arranger view (gui/views/arranger_view.cpp), driven through its pads, buttons and encoders on the tests' song,
// whose synth, kit and audio output each have a row, and its edits undone and redone as the back button does.
#include "CppUTest/TestHarness.h"
#include "firmware_host.h"
#include "gui/colour/colour.h"
#include "gui/ui/ui.h"
#include "gui/views/arranger_view.h"
#include "gui/views/automation_view.h"
#include "gui/views/performance_view.h"
#include "gui/views/session_view.h"
#include "gui/views/view.h"
#include "hid/button.h"
#include "hid/buttons.h"
#include "hid/led/pad_leds.h"
#include "hid/matrix/matrix_driver.h"
#include "instruments.h"
#include "model/clip/clip.h"
#include "model/clip/clip_instance.h"
#include "model/settings/runtime_feature_settings.h"
#include "model/song/song.h"
#include "playback/mode/arrangement.h"
#include "playback/mode/session.h"
#include "playback/playback_handler.h"
#include "processing/engines/audio_engine.h"
#include "processing/stem_export/stem_export.h"
#include "song_files.h"
#include <algorithm>
#include <array>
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

namespace {
namespace colours = deluge::gui::colours;

// The arranger with the arranger loop's community setting on: 48 ticks a pad, the synth's instance on the first 6 pads
// (0 to 288) and the kit's on the next 2 (288 to 384), so that's 8 pads long. The loop has its lane below the outputs.
class LoopedArranger {
public:
	explicit LoopedArranger(Instruments& world, bool enabled = true)
	    : arranger_(world, kPad), world_(world),
	      setting_(runtimeFeatureSettings.get(RuntimeFeatureSettingType::EnableArrangerLoop)),
	      song_loop_setting_(runtimeFeatureSettings.get(RuntimeFeatureSettingType::EnableLoopSong)),
	      midi_clock_(playbackHandler.midiOutClockEnabled) {
		runtimeFeatureSettings.set(RuntimeFeatureSettingType::EnableArrangerLoop, enabled ? 1 : 0);
		playbackHandler.midiOutClockEnabled = false;
		// The song's own tempo, which it goes back to as playback ends, unlike the Instruments'
		world.song->setClockTempoFromNumSamples(kSamplesPerTick);
		matrixDriver.noPressesHappening(false);
		Arranger::place(world.synth_clip, 0, 6 * kPad);
		Arranger::place(world.kit_clip, 6 * kPad, 2 * kPad);
		uiNeedsRendering(&arrangerView);
	}
	~LoopedArranger() {
		if (playbackHandler.playbackState != 0) {
			playbackHandler.endPlayback();
		}
		// As before anything was played
		arrangement.lastProcessedPos = 0;
		arrangement.playbackStartedAtPos = 0;
		currentPlaybackMode = playback_mode_;
		matrixDriver.noPressesHappening(false);
		playbackHandler.midiOutClockEnabled = midi_clock_;
		runtimeFeatureSettings.set(RuntimeFeatureSettingType::EnableArrangerLoop, setting_);
		runtimeFeatureSettings.set(RuntimeFeatureSettingType::EnableLoopSong, song_loop_setting_);
	}
	LoopedArranger(const LoopedArranger&) = delete;
	LoopedArranger& operator=(const LoopedArranger&) = delete;
	LoopedArranger(LoopedArranger&&) = delete;
	LoopedArranger& operator=(LoopedArranger&&) = delete;

	static constexpr int32_t kPad = 48;
	static constexpr int32_t kMutePad = kDisplayWidth;
	static constexpr int32_t kAuditionPad = kDisplayWidth + 1;

	// The row below the bottom-most output's.
	[[nodiscard]] int32_t lane() const {
		int32_t bottom = kDisplayHeight;
		for (const Output* output = world_.song->firstOutput; output != nullptr; output = output->next) {
			bottom = std::min(bottom, Arranger::rowOf(output));
		}
		CHECK(bottom > 0);
		return bottom - 1;
	}
	// Pads as the matrix driver hands them to the view shown, which can then ask it what's held.
	static void press(int32_t x, int32_t y) { matrixDriver.padAction(x, y, 127); }
	static void release(int32_t x, int32_t y) { matrixDriver.padAction(x, y, 0); }
	static void tap(int32_t x, int32_t y) {
		press(x, y);
		release(x, y);
	}
	void tapLane(int32_t x) const { tap(x, lane()); }
	// Moves a marker as its user does: a tap on it, and one on where it's to go.
	void move(int32_t from, int32_t to) const {
		tapLane(from);
		tapLane(to);
	}
	// What the grid shows on a row's 16 pads once the firmware has drawn what it was asked to: A, B, the loop between
	// them
	// (-), other colours (?), or nothing (.). In lower case, and the loop as ~, while it's switched off.
	[[nodiscard]] static std::string shownOn(int32_t y) {
		arrangerView.graphicsRoutine();
		doAnyPendingUIRendering();
		std::string s;
		for (int32_t x = 0; x < kDisplayWidth; ++x) {
			const RGB& pad = PadLEDs::image[y][x];
			s += pad == colours::green           ? 'A'
			     : pad == colours::red           ? 'B'
			     : pad == colours::yellow.dim(2) ? '-'
			     : pad == colours::green.dull()  ? 'a'
			     : pad == colours::red.dull()    ? 'b'
			     : pad == colours::yellow.dim(4) ? '~'
			     : pad == colours::black         ? '.'
			                                     : '?';
		}
		return s;
	}
	[[nodiscard]] std::string shown() const { return shownOn(lane()); }
	// The same as the marker waiting to be placed blinks: with it lit and with it dark.
	[[nodiscard]] std::string blinking() const {
		std::string s;
		const uint32_t now = AudioEngine::audioSampleTimer;
		for (const uint32_t time : {0U, 1U << 13}) {
			AudioEngine::audioSampleTimer = time;
			s += (s.empty() ? "" : " ") + shown();
		}
		AudioEngine::audioSampleTimer = now;
		return s;
	}

	static void playButton() { Buttons::buttonAction(button::PLAY, true, false); }
	// Presses play with the horizontal encoder held, which plays from the scroll position rather than from the start.
	void playFrom(int32_t pad) const {
		world_.song->xScroll[NAVIGATION_ARRANGEMENT] = pad * kPad;
		Buttons::buttonAction(button::X_ENC, true, false);
		playButton();
		Buttons::buttonAction(button::X_ENC, false, false);
		world_.song->xScroll[NAVIGATION_ARRANGEMENT] = 0;
	}
	// Moves the clock on by some ticks, as the audio engine does, each tick actioned as it falls due
	// (AudioEngine::tickSongFinalizeWindows(), which the tests don't build). A clock followed is up to the test.
	static void play(int32_t ticks) {
		const uint32_t end = AudioEngine::audioSampleTimer + (ticks * kSamplesPerTick);
		while (playbackHandler.playbackState != 0) {
			uint32_t next = playbackHandler.isInternalClockActive()
			                    ? static_cast<uint32_t>(playbackHandler.timeNextTimerTickBig >> 32)
			                    : end + 1;
			bool swung = false;
			if (playbackHandler.swungTickScheduled
			    && static_cast<int32_t>(playbackHandler.scheduledSwungTickTime - next) < 0) {
				next = playbackHandler.scheduledSwungTickTime;
				swung = true;
			}
			if (static_cast<int32_t>(next - end) > 0) {
				break;
			}
			if (static_cast<int32_t>(next - AudioEngine::audioSampleTimer) > 0) {
				AudioEngine::audioSampleTimer = next;
			}
			if (swung) {
				playbackHandler.actionSwungTick();
				playbackHandler.scheduleSwungTick();
			}
			else {
				playbackHandler.actionTimerTick();
			}
		}
		AudioEngine::audioSampleTimer = end;
	}
	// The pad the play-head is on, pad by pad while playback goes on for some pads, and whose instance is playing
	// there: the synth's (s), the kit's (k) or neither's (.). It ends in "stop" if playback does.
	[[nodiscard]] std::string playPads(int32_t pads) const {
		std::string s;
		// Halfway through the first pad
		play(kPad / 2);
		for (int32_t i = 0; i < pads; ++i) {
			if (i != 0) {
				play(kPad);
			}
			if (playbackHandler.playbackState == 0) {
				return s + (s.empty() ? "" : " ") + "stop";
			}
			const int32_t pos = arrangement.getLivePos();
			LONGS_EQUAL(kPad / 2, pos % kPad);
			s += (s.empty() ? "" : " ") + std::to_string(pos / kPad);
			s += world_.synth_clip->activeIfNoSolo ? 's' : world_.kit_clip->activeIfNoSolo ? 'k' : '.';
		}
		play(kPad / 2);
		return s;
	}

	static constexpr int32_t kSamplesPerTick = 2205;

private:
	Arranger arranger_;
	Instruments& world_;
	uint32_t setting_;
	uint32_t song_loop_setting_;
	bool midi_clock_;
	PlaybackMode* playback_mode_ = currentPlaybackMode;
};
constexpr int32_t kPad = LoopedArranger::kPad;
} // namespace

TEST_GROUP(ArrangerLoopTests){};

// With its setting off there's no loop: the row below the outputs is an empty one, playback stops at the arrangement's
// end, and a loop saved with the song stays as it was.
TEST(ArrangerLoopTests, WithTheSettingOffTheresNoLoop) {
	Instruments world;
	LoopedArranger arranger(world, false);
	world.song->arrangerLoop.start = 2 * kPad;
	world.song->arrangerLoop.end = 4 * kPad;
	STRCMP_EQUAL("................", arranger.shown().c_str());

	arranger.move(2, 3);
	arranger.tapLane(LoopedArranger::kMutePad);
	LONGS_EQUAL(2 * kPad, world.song->arrangerLoop.start);
	LONGS_EQUAL(4 * kPad, world.song->arrangerLoop.end);
	CHECK(world.song->arrangerLoop.on);

	LoopedArranger::playButton();
	STRCMP_EQUAL("0s 1s 2s 3s 4s 5s 6k 7k stop", arranger.playPads(10).c_str());
}

// An untouched loop is as long as the arrangement, and its end goes along as instances are added, lengthened, dragged
// and deleted, and as that's undone. The lane shows it at once.
TEST(ArrangerLoopTests, AnUntouchedLoopIsAsLongAsTheArrangement) {
	Instruments world;
	LoopedArranger arranger(world);
	const int32_t row = Arranger::rowOf(world.synth);
	STRCMP_EQUAL("A------B........", arranger.shown().c_str());

	LoopedArranger::tap(10, row);
	STRCMP_EQUAL("0+288 480+96", Arranger::instances(world.synth).c_str());
	STRCMP_EQUAL("A----------B....", arranger.shown().c_str());
	LoopedArranger::playButton();
	STRCMP_EQUAL("0s 1s 2s 3s 4s 5s 6k 7k 8. 9. 10s 11s 0s 1s", arranger.playPads(14).c_str());
	playbackHandler.endPlayback();

	LoopedArranger::press(10, row);
	LoopedArranger::tap(13, row);
	LoopedArranger::release(10, row);
	STRCMP_EQUAL("0+288 480+192", Arranger::instances(world.synth).c_str());
	STRCMP_EQUAL("A------------B..", arranger.shown().c_str());

	LoopedArranger::press(10, row);
	arrangerView.horizontalEncoderAction(1);
	LoopedArranger::release(10, row);
	STRCMP_EQUAL("0+288 528+192", Arranger::instances(world.synth).c_str());
	// Dragging scrolls the arranger, not the instance under the pad
	LONGS_EQUAL(kPad, world.song->xScroll[NAVIGATION_ARRANGEMENT]);
	STRCMP_EQUAL("-------------B..", arranger.shown().c_str());

	LoopedArranger::tap(10, row);
	STRCMP_EQUAL("0+288", Arranger::instances(world.synth).c_str());
	STRCMP_EQUAL("------B.........", arranger.shown().c_str());
	undo();
	STRCMP_EQUAL("0+288 528+192", Arranger::instances(world.synth).c_str());
	STRCMP_EQUAL("-------------B..", arranger.shown().c_str());
}

// An instance added or deleted while playing counts the same round.
TEST(ArrangerLoopTests, AnUntouchedLoopFollowsEditsWhilePlaying) {
	Instruments world;
	LoopedArranger arranger(world);
	const int32_t row = Arranger::rowOf(world.synth);
	LoopedArranger::playButton();
	STRCMP_EQUAL("0s 1s 2s 3s 4s 5s", arranger.playPads(6).c_str());
	LoopedArranger::tap(9, row);
	STRCMP_EQUAL("6k 7k 8. 9s 10s 0s", arranger.playPads(6).c_str());
	LoopedArranger::tap(9, row);
	STRCMP_EQUAL("1s 2s 3s 4s 5s 6k 7k 0s", arranger.playPads(8).c_str());
}

// A tap on a marker makes it blink, and the next tap puts it there. A tap on the blinking marker leaves it where it is,
// and one on the other marker makes that one blink instead.
TEST(ArrangerLoopTests, ATappedMarkerBlinksUntilItsPlaced) {
	Instruments world;
	LoopedArranger arranger(world);
	STRCMP_EQUAL("A------B........ A------B........", arranger.blinking().c_str());

	arranger.tapLane(0);
	STRCMP_EQUAL("A------B........ .------B........", arranger.blinking().c_str());
	arranger.tapLane(2);
	STRCMP_EQUAL("..A----B........ ..A----B........", arranger.blinking().c_str());

	arranger.tapLane(7);
	STRCMP_EQUAL("..A----B........ ..A----.........", arranger.blinking().c_str());
	arranger.tapLane(5);
	STRCMP_EQUAL("..A--B.......... ..A--B..........", arranger.blinking().c_str());
	LONGS_EQUAL(2 * kPad, world.song->arrangerLoop.start);
	LONGS_EQUAL(6 * kPad, world.song->arrangerLoop.end);

	arranger.tapLane(5);
	arranger.tapLane(5);
	STRCMP_EQUAL("..A--B.......... ..A--B..........", arranger.blinking().c_str());

	arranger.tapLane(5);
	arranger.tapLane(2);
	STRCMP_EQUAL("..A--B.......... ...--B..........", arranger.blinking().c_str());
	arranger.tapLane(5);
	STRCMP_EQUAL("..A--B.......... ..A--...........", arranger.blinking().c_str());
	arranger.tapLane(5);

	// A tap inside the loop or outside it moves nothing by itself
	arranger.tapLane(3);
	arranger.tapLane(12);
	STRCMP_EQUAL("..A--B.......... ..A--B..........", arranger.blinking().c_str());
}

// A marker put past the other one takes it along, and the loop keeps its length where there's room.
TEST(ArrangerLoopTests, AMarkerPutPastTheOtherTakesItAlong) {
	Instruments world;
	LoopedArranger arranger(world);
	arranger.move(7, 2);
	STRCMP_EQUAL("A-B.............", arranger.shown().c_str());

	arranger.move(0, 6);
	STRCMP_EQUAL("......A-B.......", arranger.shown().c_str());
	arranger.move(8, 4);
	STRCMP_EQUAL("..A-B...........", arranger.shown().c_str());
	arranger.move(4, 1);
	STRCMP_EQUAL("AB..............", arranger.shown().c_str());
}

// Zoomed out until A and B share a pad, that shows A, and taps on it take turns: A blinks, then B, then neither.
TEST(ArrangerLoopTests, MarkersSharingAPadTakeTurns) {
	Instruments world;
	LoopedArranger arranger(world);
	arranger.move(7, 3);
	world.song->xZoom[NAVIGATION_ARRANGEMENT] = 4 * kPad;
	uiNeedsRendering(&arrangerView);
	STRCMP_EQUAL("A............... A...............", arranger.blinking().c_str());
	arranger.tapLane(0);
	STRCMP_EQUAL("A............... ................", arranger.blinking().c_str());
	arranger.tapLane(0);
	STRCMP_EQUAL("B............... ................", arranger.blinking().c_str());
	arranger.tapLane(0);
	STRCMP_EQUAL("A............... A...............", arranger.blinking().c_str());
	LONGS_EQUAL(0, world.song->arrangerLoop.start);
	LONGS_EQUAL(4 * kPad, world.song->arrangerLoop.end);
}

// Playback goes round the loop without stopping, and what plays there does each time.
TEST(ArrangerLoopTests, PlaybackGoesRoundTheLoop) {
	Instruments world;
	LoopedArranger arranger(world);
	arranger.move(0, 4);
	arranger.move(7, 6);
	STRCMP_EQUAL("....A-B.........", arranger.shown().c_str());

	LoopedArranger::playButton();
	STRCMP_EQUAL("0s 1s 2s 3s 4s 5s 6k 4s 5s 6k 4s 5s 6k 4s", arranger.playPads(14).c_str());
	// The clock everything synced to the Deluge follows has counted on
	LONGS_EQUAL(14 * kPad, playbackHandler.getActualSwungTickCount());
	// And what's recorded into the arrangement from here on goes where the play-head is
	LONGS_EQUAL(5 * kPad, arrangement.getLivePos());
	LONGS_EQUAL(5 * kPad, playbackHandler.getActualArrangementRecordPos());
}

// Going round isn't playback beginning anew for the view: a tap on an instance as it happens still deletes that, and
// the view keeps the scroll position playback began at, which following the play-head goes by.
TEST(ArrangerLoopTests, GoingRoundLeavesTheViewAlone) {
	Instruments world;
	LoopedArranger arranger(world);
	arranger.move(7, 3);
	LoopedArranger::playButton();
	LoopedArranger::play((4 * kPad) - 1);
	world.song->xScroll[NAVIGATION_ARRANGEMENT] = 2 * kPad;
	// The kit's instance is on pads 6 and 7
	const int32_t row = Arranger::rowOf(world.kit);
	LoopedArranger::press(4, row);
	LoopedArranger::play(1);
	LONGS_EQUAL(0, arrangement.getLivePos());
	LoopedArranger::release(4, row);
	STRCMP_EQUAL("", Arranger::instances(world.kit).c_str());
	LONGS_EQUAL(0, arrangerView.xScrollWhenPlaybackStarted);
}

// A clip coming in from before A plays from where it would be there, not from its start.
TEST(ArrangerLoopTests, AClipFromBeforeAPlaysInItsPlace) {
	Instruments world;
	LoopedArranger arranger(world);
	// The synth's clip is two pads long, so pad 3 is its second half
	arranger.move(0, 3);
	arranger.move(7, 4);
	LoopedArranger::playButton();
	static_cast<void>(arranger.playPads(5));
	LoopedArranger::play(kPad / 2);
	LONGS_EQUAL((3 * kPad) + (kPad / 2), arrangement.getLivePos());
	LONGS_EQUAL(kPad + (kPad / 2), world.synth_clip->getLivePos());
}

// A note sounding as playback gets to B ends there, one as long as its clip too, though its clip doesn't play at A.
// It's a MIDI note, which would go on sounding on the instrument it's sent to. (A synth's starts in a render, which the
// tests don't build.)
TEST(ArrangerLoopTests, ANoteSoundingAtBEnds) {
	for (const int32_t length : {kPad + 12, 2 * kPad}) {
		Instruments world;
		InstrumentClip* clip = world.addMidiClip();
		LoopedArranger arranger(world);
		std::array<char, MODEL_STACK_MAX_SIZE> memory{};
		ModelStackWithNoteRow* row =
		    clip->getOrCreateNoteRowForYNote(60, world.stack(memory)->addTimelineCounter(clip));
		CHECK(row->getNoteRow()->attemptNoteAdd(0, length, 100, kNumProbabilityValues, Iterance{}, 0, row, nullptr)
		      != 0);
		const auto sounding = [&] {
			return static_cast<MIDIInstrument*>(clip->output)->arpeggiator.notes.getNumElements() != 0;
		};
		// B after the first of its instance's two pads
		Arranger::place(clip, 2 * kPad, 2 * kPad);
		arranger.move(7, 2);

		LoopedArranger::playButton();
		for (int32_t round = 0; round < 3; ++round) {
			LoopedArranger::play((2 * kPad) - 1);
			CHECK(!sounding());
			LoopedArranger::play(kPad);
			CHECK(sounding());
			LoopedArranger::play(1);
			LONGS_EQUAL(0, arrangement.getLivePos());
			CHECK(!sounding());
			CHECK(!clip->activeIfNoSolo);
		}
	}
}

// B may be past the last instance: playback goes on through the silence up to it, where it'd otherwise have stopped,
// and the arranger scrolls that far.
TEST(ArrangerLoopTests, BMayBePastTheLastInstance) {
	Instruments world;
	LoopedArranger arranger(world);
	arranger.move(7, 11);
	arranger.move(0, 6);
	STRCMP_EQUAL("......A----B....", arranger.shown().c_str());
	LoopedArranger::playButton();
	STRCMP_EQUAL("0s 1s 2s 3s 4s 5s 6k 7k 8. 9. 10. 11. 6k 7k 8.", arranger.playPads(15).c_str());
	playbackHandler.endPlayback();

	for (int32_t i = 0; i < 30; ++i) {
		arrangerView.horizontalEncoderAction(1);
		finishAnimations();
	}
	LONGS_EQUAL(12 * kPad, world.song->xScroll[NAVIGATION_ARRANGEMENT]);
}

// In an empty arrangement there's no B to tap yet, so a tap places it, and playback goes round the silence.
TEST(ArrangerLoopTests, ATapInAnEmptyArrangementPlacesB) {
	Instruments world;
	LoopedArranger arranger(world);
	world.synth->clipInstances.empty();
	world.kit->clipInstances.empty();
	STRCMP_EQUAL("A...............", arranger.shown().c_str());
	arranger.tapLane(3);
	STRCMP_EQUAL("A--B............", arranger.shown().c_str());

	LoopedArranger::playButton();
	STRCMP_EQUAL("0. 1. 2. 3. 0. 1.", arranger.playPads(6).c_str());
}

// Started past B, playback runs on to the arrangement's end and stops there.
TEST(ArrangerLoopTests, PlaybackStartedPastBRunsToTheEnd) {
	Instruments world;
	LoopedArranger arranger(world);
	arranger.move(7, 3);
	arranger.playFrom(4);
	STRCMP_EQUAL("4s 5s 6k 7k stop", arranger.playPads(6).c_str());
}

// The markers can be moved while playing. A B put ahead of the play-head is where playback next goes back to A, and
// one put behind it leaves playback to run to the end.
TEST(ArrangerLoopTests, MarkersMoveWhilePlaying) {
	Instruments world;
	LoopedArranger arranger(world);
	LoopedArranger::playButton();
	STRCMP_EQUAL("0s 1s", arranger.playPads(2).c_str());
	arranger.move(7, 3);
	STRCMP_EQUAL("2s 3s 0s 1s 2s", arranger.playPads(5).c_str());
	arranger.move(3, 5);
	arranger.move(0, 2);
	STRCMP_EQUAL("3s 4s 5s 2s 3s 4s", arranger.playPads(6).c_str());
	arranger.move(5, 3);
	STRCMP_EQUAL("5s 6k 7k stop", arranger.playPads(5).c_str());
}

// B put on the pad playing, right where it's got to, is still reached. The tap comes a tick before the pad's end.
TEST(ArrangerLoopTests, BPutOnThePadPlayingIsReached) {
	Instruments world;
	LoopedArranger arranger(world);
	LoopedArranger::playButton();
	LoopedArranger::play((3 * kPad) - 1);
	arranger.move(7, 2);
	LoopedArranger::play(1);
	LONGS_EQUAL(0, arrangement.getLivePos());
	STRCMP_EQUAL("0s 1s 2s 0s", arranger.playPads(4).c_str());
}

// The lane's mute pad switches looping off and on again, also while playing, and the lane dims meanwhile.
TEST(ArrangerLoopTests, TheMutePadSwitchesLoopingOffAndOn) {
	Instruments world;
	LoopedArranger arranger(world);
	arranger.move(7, 3);
	LoopedArranger::playButton();
	STRCMP_EQUAL("0s 1s 2s 3s 0s", arranger.playPads(5).c_str());

	arranger.tapLane(LoopedArranger::kMutePad);
	STRCMP_EQUAL("a~~b............", arranger.shown().c_str());
	STRCMP_EQUAL("1s 2s 3s 4s", arranger.playPads(4).c_str());
	arranger.tapLane(LoopedArranger::kMutePad);
	STRCMP_EQUAL("A--B............", arranger.shown().c_str());
	STRCMP_EQUAL("5s 6k 7k stop", arranger.playPads(4).c_str());

	arranger.tapLane(LoopedArranger::kMutePad);
	LoopedArranger::playButton();
	STRCMP_EQUAL("0s 1s 2s 3s 4s 5s 6k 7k stop", arranger.playPads(9).c_str());
}

// The mute pad does the same in the other views which show the arranger's: performance view and arranger automation
// view.
TEST(ArrangerLoopTests, TheMutePadWorksInTheViewsOnTopOfTheArranger) {
	Instruments world;
	LoopedArranger arranger(world);
	const int32_t lane = arranger.lane();
	arrangerView.handleStatusPadAction(lane, 127, &performanceView);
	arrangerView.handleStatusPadAction(lane, 0, &performanceView);
	CHECK(!world.song->arrangerLoop.on);
	arrangerView.handleStatusPadAction(lane, 127, &automationView);
	arrangerView.handleStatusPadAction(lane, 0, &automationView);
	CHECK(world.song->arrangerLoop.on);
}

// Play pressed with a pad inside the loop held starts from A, or goes back there while playing. A held marker's pad
// stops blinking, as it's not for moving it.
TEST(ArrangerLoopTests, PlayWithTheLoopHeldStartsFromA) {
	Instruments world;
	LoopedArranger arranger(world);
	arranger.move(0, 2);
	arranger.move(7, 4);

	LoopedArranger::press(3, arranger.lane());
	LoopedArranger::playButton();
	LoopedArranger::release(3, arranger.lane());
	STRCMP_EQUAL("2s 3s 4s 2s 3s", arranger.playPads(5).c_str());

	LoopedArranger::press(4, arranger.lane());
	LoopedArranger::playButton();
	LoopedArranger::release(4, arranger.lane());
	STRCMP_EQUAL("2s 3s 4s 2s", arranger.playPads(4).c_str());
	STRCMP_EQUAL("..A-B........... ..A-B...........", arranger.blinking().c_str());
	playbackHandler.endPlayback();

	// But not with a pad that's been let go of, nor one outside the loop
	arranger.tapLane(3);
	LoopedArranger::playButton();
	STRCMP_EQUAL("0s 1s 2s", arranger.playPads(3).c_str());
	playbackHandler.endPlayback();
	LoopedArranger::press(9, arranger.lane());
	LoopedArranger::playButton();
	LoopedArranger::release(9, arranger.lane());
	STRCMP_EQUAL("0s 1s 2s 3s 4s 2s", arranger.playPads(6).c_str());
}

// While clips play in the session, play pressed with the loop held switches to the arrangement at A.
TEST(ArrangerLoopTests, PlayWithTheLoopHeldSwitchesFromTheSessionToA) {
	Instruments world;
	LoopedArranger arranger(world);
	arranger.move(0, 2);
	deluge::gui::setRootUILowLevel(&deluge::gui::sessionView);
	world.song->lastClipInstanceEnteredStartPos = -1;
	world.synth_clip->activeIfNoSolo = true;
	LoopedArranger::playButton();
	CHECK(currentPlaybackMode == &session);
	LoopedArranger::play(kPad);

	deluge::gui::setRootUILowLevel(&arrangerView);
	arrangerView.opened();
	LoopedArranger::press(4, arranger.lane());
	LoopedArranger::playButton();
	LoopedArranger::release(4, arranger.lane());
	CHECK(currentPlaybackMode == &session);
	// The switch is made as the clip comes round
	LoopedArranger::play(kPad);
	CHECK(currentPlaybackMode == &arrangement);
	STRCMP_EQUAL("2s 3s 4s 5s 6k 7k 2s", arranger.playPads(7).c_str());
}

// Playback doesn't go round while the arrangement's recorded or its stems are exported, but runs past B to the end.
TEST(ArrangerLoopTests, NoLoopingWhileRecordingOrExporting) {
	Instruments world;
	LoopedArranger arranger(world);
	arranger.move(7, 3);

	LoopedArranger::playButton();
	playbackHandler.recording = RecordingMode::ARRANGEMENT;
	LoopedArranger::play(5 * kPad);
	LONGS_EQUAL(5 * kPad, arrangement.getLivePos());
	playbackHandler.recording = RecordingMode::OFF;
	playbackHandler.endPlayback();

	LoopedArranger::playButton();
	stemExport.processStarted = true;
	const std::string played = arranger.playPads(9);
	stemExport.processStarted = false;
	STRCMP_EQUAL("0s 1s 2s 3s 4s 5s 6k 7k stop", played.c_str());
}

// An arrangement recorded anew from the session isn't looped by the old one's markers.
TEST(ArrangerLoopTests, RecordingAnArrangementResetsTheMarkers) {
	Instruments world;
	LoopedArranger arranger(world);
	arranger.move(0, 2);
	arranger.move(7, 4);
	deluge::gui::setRootUILowLevel(&deluge::gui::sessionView);
	world.synth_clip->activeIfNoSolo = true;

	press(button::RECORD);
	press(button::SESSION_VIEW);
	release(button::SESSION_VIEW);
	release(button::RECORD);
	CHECK(playbackHandler.recording == RecordingMode::ARRANGEMENT);
	LONGS_EQUAL(0, world.song->arrangerLoop.start);
	LONGS_EQUAL(0, world.song->arrangerLoop.end);
	playbackHandler.endPlayback();
	deluge::gui::setRootUILowLevel(&arrangerView);
}

// Clearing the arrangement resets the markers, so the next one isn't looped by them. Looping stays off if it was.
TEST(ArrangerLoopTests, ClearingTheArrangementResetsTheMarkers) {
	Instruments world;
	LoopedArranger arranger(world);
	arranger.move(0, 2);
	arranger.move(7, 4);
	arranger.tapLane(LoopedArranger::kMutePad);

	press(button::X_ENC);
	press(button::BACK);
	release(button::BACK);
	release(button::X_ENC);
	STRCMP_EQUAL("", Arranger::instances(world.synth).c_str());
	LONGS_EQUAL(0, world.song->arrangerLoop.start);
	LONGS_EQUAL(0, world.song->arrangerLoop.end);
	CHECK(!world.song->arrangerLoop.on);
}

// Loop Song sends playback back to the song's start at its end, the arranger loop to A at B. With both on, playback
// before B goes round the loop, and playback past it gets to the song's end and from its start into the loop.
TEST(ArrangerLoopTests, TheLoopGoesTogetherWithLoopSong) {
	Instruments world;
	LoopedArranger arranger(world);
	runtimeFeatureSettings.set(RuntimeFeatureSettingType::EnableLoopSong, 1);
	world.song->loopSong = true;
	// Untouched, the loop goes round the same whole arrangement
	LoopedArranger::playButton();
	STRCMP_EQUAL("0s 1s 2s 3s 4s 5s 6k 7k 0s 1s", arranger.playPads(10).c_str());
	playbackHandler.endPlayback();

	arranger.move(0, 2);
	arranger.move(7, 4);
	LoopedArranger::playButton();
	STRCMP_EQUAL("0s 1s 2s 3s 4s 2s 3s 4s", arranger.playPads(8).c_str());
	playbackHandler.endPlayback();

	arranger.playFrom(6);
	STRCMP_EQUAL("6k 7k 0s 1s 2s 3s 4s 2s", arranger.playPads(8).c_str());
	playbackHandler.endPlayback();

	arranger.tapLane(LoopedArranger::kMutePad);
	arranger.playFrom(6);
	STRCMP_EQUAL("6k 7k 0s 1s 2s 3s 4s 5s", arranger.playPads(8).c_str());
}

// The song's own automation is played from A on again each time round.
TEST(ArrangerLoopTests, TheSongsAutomationGoesRoundWithTheLoop) {
	Instruments world;
	LoopedArranger arranger(world);
	std::array<char, MODEL_STACK_MAX_SIZE> memory{};
	ModelStackWithThreeMainThings* stack = world.song->setupModelStackWithSongAsTimelineCounter(memory.data());
	ModelStackWithAutoParam* pan =
	    stack
	        ->addParamCollectionAndId(stack->paramManager->getUnpatchedParamSet(),
	                                  stack->paramManager->getUnpatchedParamSetSummary(), params::UNPATCHED_PAN)
	        ->addAutoParam(world.song->paramManager.getUnpatchedParamSet()->params + params::UNPATCHED_PAN);
	constexpr int32_t kLeft = -(1 << 30);
	constexpr int32_t kRight = 1 << 30;
	pan->autoParam->setValueForRegion(0, 3 * kPad, kLeft, pan);
	pan->autoParam->setValueForRegion(3 * kPad, 2 * kPad, kRight, pan);
	arranger.move(0, 2);
	arranger.move(7, 4);

	LoopedArranger::playButton();
	std::string heard;
	LoopedArranger::play(kPad / 2);
	for (int32_t i = 0; i < 9; ++i) {
		heard += pan->autoParam->getCurrentValue() < 0 ? 'L' : 'R';
		LoopedArranger::play(kPad);
	}
	// Pads 0 1 2 3 4, 2 3 4, 2
	STRCMP_EQUAL("LLLRRLRRL", heard.c_str());
}

// Following an external MIDI clock, playback goes round the loop too.
TEST(ArrangerLoopTests, PlaybackFollowingAnExternalClockGoesRoundTheLoop) {
	Instruments world;
	LoopedArranger arranger(world);
	arranger.move(0, 1);
	arranger.move(7, 3);
	const bool clock_in = playbackHandler.midiInClockEnabled;
	playbackHandler.midiInClockEnabled = true;
	playbackHandler.startMessageReceived();
	CHECK(playbackHandler.isExternalClockActive());
	std::string pads;
	const int32_t ticks_a_clock = 1 << world.song->insideWorldTickMagnitude;
	for (int32_t tick = 0; tick < 9 * kPad; tick += ticks_a_clock) {
		playbackHandler.clockMessageReceived(0);
		LoopedArranger::play(ticks_a_clock);
		if (tick % kPad == kPad / 2) {
			pads += std::to_string(arrangement.getLivePos() / kPad);
		}
	}
	playbackHandler.stopMessageReceived();
	playbackHandler.midiInClockEnabled = clock_in;
	STRCMP_EQUAL("012312312", pads.c_str());
}

// The lane is no output: its audition pad makes none, as an empty row's would.
TEST(ArrangerLoopTests, TheLanesAuditionPadMakesNoOutput) {
	Instruments world;
	LoopedArranger arranger(world);
	const int32_t outputs = world.song->getNumOutputs();
	firmware_host::popupTextShown().clear();
	arranger.tapLane(LoopedArranger::kAuditionPad);
	LONGS_EQUAL(outputs, world.song->getNumOutputs());
	LONGS_EQUAL(UI_MODE_NONE, currentUIMode);
	STRCMP_EQUAL("Loop", firmware_host::popupTextShown().c_str());
}

// With an instance held, which other pads are for lengthening or moving, the lane's pads do nothing.
TEST(ArrangerLoopTests, TheLaneIgnoresPadsWhileAnInstanceIsHeld) {
	Instruments world;
	LoopedArranger arranger(world);
	const int32_t row = Arranger::rowOf(world.synth);
	LoopedArranger::press(0, row);
	arranger.move(0, 3);
	arranger.tapLane(LoopedArranger::kMutePad);
	LoopedArranger::release(0, row);
	LONGS_EQUAL(0, world.song->arrangerLoop.start);
	CHECK(world.song->arrangerLoop.on);
	arranger.tapLane(2);
	LONGS_EQUAL(0, world.song->arrangerLoop.start);
}

// The lane scrolls with the outputs, staying below the bottom-most one, and off the screen's bottom once that's there.
TEST(ArrangerLoopTests, TheLaneScrollsWithTheOutputs) {
	Instruments world;
	LoopedArranger arranger(world);
	const int32_t lane = arranger.lane();
	arrangerView.verticalEncoderAction(1, false);
	LONGS_EQUAL(lane - 1, arranger.lane());
	STRCMP_EQUAL("A------B........", arranger.shown().c_str());
	STRCMP_EQUAL("................", LoopedArranger::shownOn(lane - 2).c_str());

	for (int32_t i = 0; i < lane; ++i) {
		arrangerView.verticalEncoderAction(1, false);
	}
	for (int32_t y = 0; y < kDisplayHeight; ++y) {
		CHECK(LoopedArranger::shownOn(y).find('A') == std::string::npos);
	}
}

// The markers and whether looping's on are saved with the song.
TEST(ArrangerLoopTests, TheLoopIsSavedWithTheSong) {
	Instruments world;
	LoopedArranger arranger(world);
	arranger.move(0, 2);
	arranger.move(7, 4);
	arranger.tapLane(LoopedArranger::kMutePad);
	std::string file = save(*world.song);
	Song* loaded = load(file);
	LONGS_EQUAL(2 * kPad, loaded->arrangerLoop.start);
	LONGS_EQUAL(5 * kPad, loaded->arrangerLoop.end);
	CHECK(!loaded->arrangerLoop.on);
	loaded->~Song();
	delugeDealloc(loaded);
}

// An untouched loop leaves the song's file as it was without one, and a song without one gets an untouched loop.
TEST(ArrangerLoopTests, AnUntouchedLoopIsntSaved) {
	Instruments world;
	LoopedArranger arranger(world);
	std::string file = save(*world.song);
	CHECK(file.find("arrangerLoop") == std::string::npos);
	Song* loaded = load(file);
	LONGS_EQUAL(0, loaded->arrangerLoop.start);
	LONGS_EQUAL(0, loaded->arrangerLoop.end);
	CHECK(loaded->arrangerLoop.on);
	loaded->~Song();
	delugeDealloc(loaded);
}

// A file with markers that make no sense loads, and what's played makes sense: a B before A is taken as not placed.
TEST(ArrangerLoopTests, ADamagedLoopLoads) {
	Instruments world;
	LoopedArranger arranger(world);
	arranger.move(0, 2);
	arranger.move(7, 4);
	const std::string file = save(*world.song);
	const auto loadedWith = [&](std::string const& start, std::string const& end) {
		std::string damaged = file;
		const auto set = [&](std::string const& name, std::string const& value) {
			const size_t from = damaged.find(name + "=\"") + name.size() + 2;
			damaged.replace(from, damaged.find('"', from) - from, value);
		};
		set("arrangerLoopStart", start);
		set("arrangerLoopEnd", end);
		Song* loaded = load(damaged);
		const ArrangerLoop loop = loaded->arrangerLoop;
		loaded->~Song();
		delugeDealloc(loaded);
		return loop;
	};
	const ArrangerLoop negative = loadedWith("-96", "-48");
	LONGS_EQUAL(0, negative.start);
	LONGS_EQUAL(0, negative.end);
	LONGS_EQUAL(kMaxSequenceLength, loadedWith("96", "2147483647").end);
	const ArrangerLoop::Region crossed = loadedWith("96", "48").getRegion(8 * kPad);
	LONGS_EQUAL(96, crossed.start);
	LONGS_EQUAL(8 * kPad, crossed.end);
}
