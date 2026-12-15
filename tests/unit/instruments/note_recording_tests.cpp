// Notes recorded from the clip view's audition pads while the song plays and records: the clip view's own handling
// (InstrumentClipView::auditionPadAction()) through to the clip's and its row's (InstrumentClip::recordNoteOn() and
// recordNoteOff(), NoteRow::recordNoteOff()), and what doubling the clip then makes of the row's notes.
#include "CppUTest/TestHarness.h"
#include "firmware_host.h"
#include "gui/ui/ui.h"
#include "gui/views/instrument_clip_view.h"
#include "hid/button.h"
#include "hid/buttons.h"
#include "hid/led/pad_leds.h"
#include "instruments.h"
#include "model/note/note.h"
#include "processing/engines/audio_engine.h"
#include "storage/flash_storage.h"
#include <algorithm>
#include <array>
#include <utility>
#include <vector>

TEST_GROUP(NoteRecordingTests){};

namespace {
// The kit's row, as the clip view shows it: on the bottom row of pads, with its audition pad on the right.
constexpr int32_t kRowY = 0;
// The instruments' tempo (Instruments).
constexpr uint32_t kSamplesPerTick = 2205;

void press(deluge::hid::Button b) {
	Buttons::buttonAction(b, true, false);
}
void release(deluge::hid::Button b) {
	Buttons::buttonAction(b, false, false);
}
void holdAudition() {
	instrumentClipView.padAction(kDisplayWidth + 1, kRowY, 127);
}
void releaseAudition() {
	instrumentClipView.padAction(kDisplayWidth + 1, kRowY, 0);
}
// The clip doubled, as shift and the horizontal encoder's button do, and the zoom out that shows it ended, as the
// pads' driver ends it once it's had its time (PadLEDs::renderZoom()).
void doubleClip() {
	press(deluge::hid::button::SHIFT);
	press(deluge::hid::button::X_ENC);
	release(deluge::hid::button::X_ENC);
	release(deluge::hid::button::SHIFT);
	if (isUIModeActive(UI_MODE_HORIZONTAL_ZOOM)) {
		AudioEngine::audioSampleTimer += kSampleRate;
		PadLEDs::renderZoom();
	}
}

// The kit's clip in the clip view, one bar of 96 ticks across the grid, six a column.
class KitClipView {
public:
	explicit KitClipView(Instruments& world) : world_(world) {
		world.song->setCurrentClip(world.kit_clip);
		world.song->xZoom[NAVIGATION_CLIP] = 6;
		world.song->xScroll[NAVIGATION_CLIP] = 0;
		world.kit_clip->yScroll = 0;
		deluge::gui::changeRootUI(&instrumentClipView);
	}
	~KitClipView() {
		world_.song->setCurrentClip(nullptr);
		firmware_host::showNoUI();
	}
	KitClipView(const KitClipView&) = delete;
	KitClipView& operator=(const KitClipView&) = delete;
	KitClipView(KitClipView&&) = delete;
	KitClipView& operator=(KitClipView&&) = delete;

	// Where the kit's row is playing, in its own length.
	[[nodiscard]] int32_t rowPos() const {
		std::array<char, MODEL_STACK_MAX_SIZE> memory{};
		return static_cast<int32_t>(world_.row->getLivePos(
		    world_.stack(memory)->addTimelineCounter(world_.kit_clip)->addNoteRow(0, world_.row)));
	}

private:
	Instruments& world_;
};

// The kit's clip playing alone on the internal clock, as pressing play starts it, and recording, as pressing record
// with it playing does, for as long as this lives.
class Recording {
public:
	// Plays the kit's clip, or the clip given, alone
	explicit Recording(Instruments& world, Clip* playing = nullptr) : midi_clock_(playbackHandler.midiOutClockEnabled) {
		if (playing == nullptr) {
			playing = world.kit_clip;
		}
		for (int32_t i = 0; i < world.song->sessionClips.getNumElements(); ++i) {
			Clip* clip = world.song->sessionClips.getClipAtIndex(i);
			clip->activeIfNoSolo = clip == playing;
		}
		playbackHandler.midiOutClockEnabled = false;
		playbackHandler.setupPlaybackUsingInternalClock();
		playbackHandler.recording = RecordingMode::NORMAL;
	}
	~Recording() {
		playbackHandler.recording = RecordingMode::OFF;
		playbackHandler.endPlayback();
		playbackHandler.midiOutClockEnabled = midi_clock_;
	}
	Recording(const Recording&) = delete;
	Recording& operator=(const Recording&) = delete;
	Recording(Recording&&) = delete;
	Recording& operator=(Recording&&) = delete;

	// Plays on for some ticks of the song's tempo, as the audio engine does: each of the clock's ticks actioned as it
	// falls due (AudioEngine::tickSongFinalizeWindows(), which the tests don't build).
	static void play(int32_t ticks) {
		const uint32_t end = AudioEngine::audioSampleTimer + (static_cast<uint32_t>(ticks) * kSamplesPerTick);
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
			if (static_cast<int32_t>(end - AudioEngine::audioSampleTimer) <= 0) {
				break;
			}
			AudioEngine::audioSampleTimer += std::min(next, end) - AudioEngine::audioSampleTimer;
		}
	}

private:
	bool midi_clock_;
};
} // namespace

// With the clip playing in reverse and the row one step shorter, so that it loops on its own, a note recorded from
// the row's audition pad goes where the row was playing: in reverse it runs from where the pad was released to where
// it was pressed, as recording placed the pressed note, inside the row. A few loops in, the row has drifted from the
// clip, which it no longer goes by.
TEST(NoteRecordingTests, ANoteRecordedInAReversedClipGoesWhereItsShorterRowPlays) {
	Instruments world;
	KitClipView clip_view(world);
	std::array<char, MODEL_STACK_MAX_SIZE> memory{};
	world.kit_clip->setSequenceDirectionMode(world.stack(memory)->addTimelineCounter(world.kit_clip),
	                                         SequenceDirection::REVERSE);
	// The row one step shorter: its audition pad held and the horizontal encoder turned back one.
	holdAudition();
	instrumentClipView.horizontalEncoderAction(-1);
	releaseAudition();
	const int32_t row_length = world.row->loopLengthIfIndependent;

	int32_t placed_at = -1;
	int32_t released_at = 0;
	{
		Recording recording(world);
		Recording::play(200);
		holdAudition();
		if (world.row->notes.getNumElements() == 1) {
			placed_at = world.row->notes.getElement(0)->pos;
		}
		Recording::play(12);
		released_at = clip_view.rowPos();
		releaseAudition();
	}
	const int32_t num_notes = world.row->notes.getNumElements();
	const Note* note = num_notes == 1 ? world.row->notes.getElement(0) : nullptr;

	LONGS_EQUAL(90, row_length);
	CHECK(placed_at >= 0);
	LONGS_EQUAL(1, num_notes);
	LONGS_EQUAL(released_at, note->pos);
	LONGS_EQUAL(placed_at - released_at, note->length);
	CHECK(note->pos + note->length <= row_length);
}

// Recorded right after playback starts, with the clip on its last column, which the shorter row doesn't reach, the
// note still goes inside the row, and doubling the clip then repeats it, as doubling repeats any note.
TEST(NoteRecordingTests, ANoteRecordedInAReversedClipsLastColumnIsRepeatedByDoubling) {
	Instruments world;
	KitClipView clip_view(world);
	std::array<char, MODEL_STACK_MAX_SIZE> memory{};
	world.kit_clip->setSequenceDirectionMode(world.stack(memory)->addTimelineCounter(world.kit_clip),
	                                         SequenceDirection::REVERSE);
	holdAudition();
	instrumentClipView.horizontalEncoderAction(-1);
	releaseAudition();

	// Unquantized, so the note goes where the pad is pressed, while the clip is still on its last column
	const uint8_t quantize = FlashStorage::recordQuantizeLevel;
	FlashStorage::recordQuantizeLevel = 0;
	int32_t released_at = 0;
	{
		Recording recording(world);
		Recording::play(1);
		holdAudition();
		Recording::play(2);
		released_at = clip_view.rowPos();
		releaseAudition();
	}
	FlashStorage::recordQuantizeLevel = quantize;
	const int32_t recorded_at = world.row->notes.getNumElements() == 1 ? world.row->notes.getElement(0)->pos : -1;
	doubleClip();
	const int32_t num_notes = world.row->notes.getNumElements();

	LONGS_EQUAL(released_at, recorded_at);
	LONGS_EQUAL(192, world.kit_clip->loopLength);
	LONGS_EQUAL(180, world.row->loopLengthIfIndependent);
	LONGS_EQUAL(2, num_notes);
	LONGS_EQUAL(recorded_at, world.row->notes.getElement(0)->pos);
	LONGS_EQUAL(recorded_at + 90, world.row->notes.getElement(1)->pos);
}

// A note past its row's end, which the row never plays, as recording into a reversed clip used to leave: doubling the
// clip drops it, as it drops any note past the row's end, and leaves the row with no notes, without reading the note
// it dropped.
TEST(NoteRecordingTests, DoublingDropsANotePastItsRowsEnd) {
	Instruments world;
	KitClipView clip_view(world);
	holdAudition();
	instrumentClipView.horizontalEncoderAction(-1);
	releaseAudition();
	const int32_t i = world.row->notes.insertAtKey(94);
	CHECK(i >= 0);
	Note* note = world.row->notes.getElement(i);
	note->setLength(2);
	note->setVelocity(64);
	note->setLift(kDefaultLiftValue);
	note->setProbability(kNumProbabilityValues);
	note->setIterance(kDefaultIteranceValue);
	note->setFill(FillMode::OFF);

	doubleClip();

	LONGS_EQUAL(180, world.row->loopLengthIfIndependent);
	LONGS_EQUAL(0, world.row->notes.getNumElements());
}

// With the clip playing in reverse, a note recorded on the next loop ahead of notes already recorded, which recording
// quantizes to the step it's about to reach, keeps the length it was held for, and the notes after it in that loop
// still play. A note near the loop's start, which plays before it, means the row is playing when it's recorded.
TEST(NoteRecordingTests, ANoteRecordedInReverseAheadOfOthersLeavesThemPlaying) {
	Instruments world;
	KitClipView clip_view(world);
	std::array<char, MODEL_STACK_MAX_SIZE> memory{};
	world.kit_clip->setSequenceDirectionMode(world.stack(memory)->addTimelineCounter(world.kit_clip),
	                                         SequenceDirection::REVERSE);
	int32_t placed_at = -1;
	int32_t released_at = 0;
	int32_t num_later_notes = 0;
	int32_t started = 0;
	{
		Recording recording(world);
		// The first loop's notes: one near its start, and two later in it.
		for (auto [wait, hold] : std::array<std::pair<int32_t, int32_t>, 3>{{{2, 3}, {19, 6}, {26, 6}}}) {
			Recording::play(wait);
			holdAudition();
			Recording::play(hold);
			releaseAudition();
		}
		// On the next loop, past the first note and ahead of the other two.
		Recording::play(44);
		const int32_t pressed_at = clip_view.rowPos();
		for (int32_t k = 0; k < world.row->notes.getNumElements(); ++k) {
			num_later_notes += world.row->notes.getElement(k)->pos < pressed_at - 6 ? 1 : 0;
		}
		holdAudition();
		for (int32_t k = 0; k < world.row->notes.getNumElements(); ++k) {
			const int32_t pos = world.row->notes.getElement(k)->pos;
			if (pos < pressed_at && pos >= pressed_at - 6) {
				placed_at = pos;
			}
		}
		Recording::play(6);
		released_at = clip_view.rowPos();
		releaseAudition();
		// The rest of the loop, each note starting as the row marks it playing.
		bool playing = world.row->sequenced;
		for (int32_t pos = clip_view.rowPos(); pos > 0; pos = clip_view.rowPos()) {
			Recording::play(1);
			started += (world.row->sequenced && !playing) ? 1 : 0;
			playing = world.row->sequenced;
			if (clip_view.rowPos() > pos) {
				break;
			}
		}
	}
	const Note* recorded = nullptr;
	for (int32_t k = 0; k < world.row->notes.getNumElements(); ++k) {
		if (world.row->notes.getElement(k)->pos == released_at) {
			recorded = world.row->notes.getElement(k);
		}
	}

	LONGS_EQUAL(2, num_later_notes);
	LONGS_EQUAL(num_later_notes, started);
	CHECK(placed_at >= 0);
	CHECK(recorded != nullptr);
	LONGS_EQUAL(placed_at - released_at, recorded->length);
}
