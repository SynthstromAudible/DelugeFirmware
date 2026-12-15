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
// the row's audition pad goes where the row was playing: in reverse it ends where recording placed the pressed note,
// which the row reaches first, and lasts as long as the pad was held, inside the row. A few loops in, the row has
// drifted from the clip, which it no longer goes by.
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
	{
		Recording recording(world);
		Recording::play(200);
		holdAudition();
		if (world.row->notes.getNumElements() == 1) {
			placed_at = world.row->notes.getElement(0)->pos;
		}
		Recording::play(12);
		releaseAudition();
	}
	const int32_t num_notes = world.row->notes.getNumElements();
	const Note* note = num_notes == 1 ? world.row->notes.getElement(0) : nullptr;

	LONGS_EQUAL(90, row_length);
	CHECK(placed_at >= 0);
	LONGS_EQUAL(1, num_notes);
	LONGS_EQUAL(placed_at + 1, note->pos + note->length);
	LONGS_EQUAL(12, note->length);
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
		releaseAudition();
		// The rest of the loop, each note starting as the row marks it playing.
		bool playing = world.row->sequenced;
		for (int32_t pos = clip_view.rowPos(); pos > 0; pos = clip_view.rowPos()) {
			Recording::play(1);
			// Not the next loop's notes, which start as the row gets back round to its end
			if (clip_view.rowPos() == 0 || clip_view.rowPos() > pos) {
				break;
			}
			started += (world.row->sequenced && !playing) ? 1 : 0;
			playing = world.row->sequenced;
		}
	}
	const Note* recorded = nullptr;
	for (int32_t k = 0; k < world.row->notes.getNumElements(); ++k) {
		const Note* note = world.row->notes.getElement(k);
		if (note->pos + note->length == placed_at + 1) {
			recorded = note;
		}
	}

	LONGS_EQUAL(2, num_later_notes);
	LONGS_EQUAL(num_later_notes, started);
	CHECK(placed_at >= 0);
	CHECK(recorded != nullptr);
	LONGS_EQUAL(6, recorded->length);
}

namespace {
// How long the note held across another is held.
constexpr int32_t kHeldAcross = 30;

struct HeldNote {
	int32_t placed_at = -1;
	int32_t num_notes = 0;
	int32_t pos = -1;
	int32_t length = 0;
};

// A note recorded on the first loop, then, on the next loop, one held across it, in the direction the clip plays.
HeldNote holdANoteAcrossAnother(Instruments& world, KitClipView& clip_view, bool reversed) {
	std::array<char, MODEL_STACK_MAX_SIZE> memory{};
	if (reversed) {
		world.kit_clip->setSequenceDirectionMode(world.stack(memory)->addTimelineCounter(world.kit_clip),
		                                         SequenceDirection::REVERSE);
	}
	HeldNote held;
	Recording recording(world);
	Recording::play(24);
	holdAudition();
	Recording::play(6);
	releaseAudition();
	Recording::play(80);
	const int32_t old_pos = world.row->notes.getElement(0)->pos;
	holdAudition();
	for (int32_t k = 0; k < world.row->notes.getNumElements(); ++k) {
		if (world.row->notes.getElement(k)->pos != old_pos) {
			held.placed_at = world.row->notes.getElement(k)->pos;
		}
	}
	Recording::play(kHeldAcross);
	releaseAudition();
	held.num_notes = world.row->notes.getNumElements();
	if (held.num_notes == 1) {
		held.pos = world.row->notes.getElement(0)->pos;
		held.length = world.row->notes.getElement(0)->length;
	}
	return held;
}
} // namespace

// A note recorded on the next loop and held across a note recorded on the first, which the row doesn't play while its
// audition pad is held, overwrites it: it runs from where it was placed to where it was released, and the other note
// is gone, as what was heard.
TEST(NoteRecordingTests, ANoteHeldAcrossAnotherWhileRecordingOverwritesIt) {
	Instruments world;
	KitClipView clip_view(world);
	const HeldNote held = holdANoteAcrossAnother(world, clip_view, false);

	CHECK(held.placed_at >= 0);
	LONGS_EQUAL(1, held.num_notes);
	LONGS_EQUAL(held.placed_at, held.pos);
	LONGS_EQUAL(kHeldAcross, held.length);
}

// The same with the clip playing in reverse: the note runs from where it was released to where it was placed.
TEST(NoteRecordingTests, ANoteHeldAcrossAnotherWhileRecordingInReverseOverwritesIt) {
	Instruments world;
	KitClipView clip_view(world);
	const HeldNote held = holdANoteAcrossAnother(world, clip_view, true);

	CHECK(held.placed_at >= 0);
	LONGS_EQUAL(1, held.num_notes);
	LONGS_EQUAL(held.placed_at + 1, held.pos + held.length);
	LONGS_EQUAL(kHeldAcross, held.length);
}

namespace {
// A row's notes, as where each is and how long.
using Notes = std::vector<std::pair<int32_t, int32_t>>;
Notes notesOf(NoteRow& row) {
	Notes notes;
	for (int32_t k = 0; k < row.notes.getNumElements(); ++k) {
		const Note* note = row.notes.getElement(k);
		notes.emplace_back(note->pos, note->length);
	}
	return notes;
}

Notes notesOf(const Instruments& world) {
	return notesOf(*world.row);
}

struct Tap {
	Notes before; // The row's notes as the tap's pad is pressed
	Notes after;  // and once it's released
};

// Two notes recorded, then a tap pressed with the row at press_at and released hold ticks later, before the row
// reaches the note on that quantizing placed after the press.
Tap tapBeforeItsNoteOn(Instruments& world, KitClipView& clip_view, bool reversed, int32_t press_at, int32_t hold) {
	std::array<char, MODEL_STACK_MAX_SIZE> memory{};
	if (reversed) {
		world.kit_clip->setSequenceDirectionMode(world.stack(memory)->addTimelineCounter(world.kit_clip),
		                                         SequenceDirection::REVERSE);
	}
	Tap tap;
	Recording recording(world);
	for (int32_t gap : {24, 18}) {
		Recording::play(gap);
		holdAudition();
		Recording::play(6);
		releaseAudition();
	}
	for (int32_t ticks = 0; clip_view.rowPos() != press_at && ticks < 200; ++ticks) {
		Recording::play(1);
	}
	tap.before = notesOf(world);
	holdAudition();
	Recording::play(hold);
	releaseAudition();
	tap.after = notesOf(world);
	return tap;
}

// The tap leaves a note as long as it was held where it was quantized to, and every note there before as it was.
void checkTheOtherNotesAreLeftAlone(const Tap& tap, int32_t hold) {
	LONGS_EQUAL(2, tap.before.size());
	LONGS_EQUAL(tap.before.size() + 1, tap.after.size());
	for (const auto& note : tap.before) {
		CHECK(std::ranges::find(tap.after, note) != tap.after.end());
	}
	for (const auto& note : tap.after) {
		if (std::ranges::find(tap.before, note) == tap.before.end()) {
			LONGS_EQUAL(hold, note.second);
		}
	}
}
} // namespace

// A tap on the loop's last step, quantized to the next loop's start and released before the row gets there, keeps its
// note, as long as the tap, and leaves the notes already recorded as they were: it wasn't held across them.
TEST(NoteRecordingTests, ATapReleasedBeforeItsNoteOnLeavesTheOtherNotesAlone) {
	Instruments world;
	KitClipView clip_view(world);
	checkTheOtherNotesAreLeftAlone(tapBeforeItsNoteOn(world, clip_view, false, 92, 2), 2);
}

// The same in reverse, with the tap as the loop comes round again, ahead of the notes already recorded.
TEST(NoteRecordingTests, ATapReleasedBeforeItsNoteOnInReverseLeavesTheOtherNotesAlone) {
	Instruments world;
	KitClipView clip_view(world);
	checkTheOtherNotesAreLeftAlone(tapBeforeItsNoteOn(world, clip_view, true, 91, 2), 2);
}

// Quantizing moves a recorded note's start to the nearest step, and its end as far, so it lasts as long as its pad was
// held: pressed a little after a step or a little before one, and in reverse.
TEST(NoteRecordingTests, ANoteMovedByQuantizingLastsAsLongAsItWasHeld) {
	for (bool reversed : {false, true}) {
		Instruments world;
		KitClipView clip_view(world);
		std::array<char, MODEL_STACK_MAX_SIZE> memory{};
		if (reversed) {
			world.kit_clip->setSequenceDirectionMode(world.stack(memory)->addTimelineCounter(world.kit_clip),
			                                         SequenceDirection::REVERSE);
		}
		Notes notes;
		{
			Recording recording(world);
			// Two ticks after the step at 24 (reversed, 72), then two before the step at 48 (reversed, 48)
			for (int32_t gap : {26, 14}) {
				Recording::play(gap);
				holdAudition();
				Recording::play(7);
				releaseAudition();
			}
		}
		notes = notesOf(world);

		LONGS_EQUAL(2, notes.size());
		for (const auto& [pos, length] : notes) {
			LONGS_EQUAL(7, length);
			// Starting on a step: in reverse, a note starts at its end
			LONGS_EQUAL(0, (reversed ? pos + length : pos) % 12);
		}
	}
}

namespace {
// The row's notes after recording each {press at, hold} in turn, each pressed when the row next plays its position, in
// a clip playing forward or in reverse.
Notes recordInTurn(Instruments& world, KitClipView& clip_view, bool reversed,
                   std::initializer_list<std::pair<int32_t, int32_t>> presses) {
	std::array<char, MODEL_STACK_MAX_SIZE> memory{};
	if (reversed) {
		world.kit_clip->setSequenceDirectionMode(world.stack(memory)->addTimelineCounter(world.kit_clip),
		                                         SequenceDirection::REVERSE);
	}
	Recording recording(world);
	Recording::play(1);
	for (auto [at, hold] : presses) {
		for (int32_t ticks = 0; clip_view.rowPos() != at && ticks < 200; ++ticks) {
			Recording::play(1);
		}
		holdAudition();
		Recording::play(hold);
		releaseAudition();
	}
	return notesOf(world);
}
} // namespace

// A note recorded inside a long note, on the next loop, is kept, and the long note is cut where it starts, as what was
// heard: before, the row refused the note on, so the tap left no note, and its release cut the long note instead.
TEST(NoteRecordingTests, ANoteRecordedInsideAnotherCutsIt) {
	Instruments world;
	KitClipView clip_view(world);
	// Pressed just before the steps at 0 and 12
	const Notes notes = recordInTurn(world, clip_view, false, {{94, 40}, {10, 3}});

	CHECK((notes == Notes{{0, 12}, {12, 3}}));
}

// The same in reverse, where the long note keeps the part played before the new note, from its end down to the new
// note's.
TEST(NoteRecordingTests, ANoteRecordedInsideAnotherInReverseCutsIt) {
	Instruments world;
	KitClipView clip_view(world);
	// Pressed just before the steps at 84 and 72
	const Notes notes = recordInTurn(world, clip_view, true, {{86, 40}, {74, 3}});

	CHECK((notes == Notes{{69, 3}, {72, 12}}));
}

// A note recorded on the step where another starts, on the next loop, replaces it: before, the row refused the note
// on, and its release lengthened another note instead.
TEST(NoteRecordingTests, ANoteRecordedOnAnothersStepReplacesIt) {
	for (bool reversed : {false, true}) {
		Instruments world;
		KitClipView clip_view(world);
		// Pressed just before the step at 12, then at 84 in reverse, both times
		const int32_t at = reversed ? 86 : 10;
		const Notes notes = recordInTurn(world, clip_view, reversed, {{at, 4}, {at, 20}});

		CHECK((notes == (reversed ? Notes{{64, 20}} : Notes{{12, 20}})));
	}
}

// In reverse, a note recorded on the loop's first step, which goes at the row's last tick, inside a long note held
// round the loop's end, cuts that note to the part played before it, which is at the loop's start: before, it was left
// starting past the row's end.
TEST(NoteRecordingTests, ANoteRecordedInReverseOnTheLoopsFirstStepCutsANoteRoundTheLoopsEnd) {
	Instruments world;
	KitClipView clip_view(world);
	// Pressed just after the step at 12 and held round the loop's end, then just before the step at 0
	const Notes notes = recordInTurn(world, clip_view, true, {{10, 20}, {5, 3}});

	CHECK((notes == Notes{{0, 12}, {93, 3}}));
}

namespace {
// Recording, as RECORD then PLAY start it, with a bar's count-in, in the clip given.
class CountIn {
public:
	CountIn(Instruments& world, Clip* clip)
	    : midi_clock_(playbackHandler.midiOutClockEnabled), count_in_bars_(playbackHandler.countInBars) {
		for (int32_t i = 0; i < world.song->sessionClips.getNumElements(); ++i) {
			Clip* other = world.song->sessionClips.getClipAtIndex(i);
			other->activeIfNoSolo = other == clip;
		}
		playbackHandler.midiOutClockEnabled = false;
		playbackHandler.countInBars = 1;
		playbackHandler.recording = RecordingMode::NORMAL;
		playbackHandler.setupPlaybackUsingInternalClock();
		CHECK(playbackHandler.ticksLeftInCountIn > 0);
	}
	~CountIn() {
		playbackHandler.recording = RecordingMode::OFF;
		playbackHandler.endPlayback();
		playbackHandler.midiOutClockEnabled = midi_clock_;
		playbackHandler.countInBars = count_in_bars_;
	}
	CountIn(const CountIn&) = delete;
	CountIn& operator=(const CountIn&) = delete;
	CountIn(CountIn&&) = delete;
	CountIn& operator=(CountIn&&) = delete;

	// Plays on until the count-in has that many ticks left
	static void playUntilTicksLeft(int32_t ticks) {
		for (int32_t i = 0; playbackHandler.getTimeLeftInCountIn() > ticks * kSamplesPerTick && i < 2000; ++i) {
			Recording::play(1);
		}
	}

private:
	bool midi_clock_;
	uint8_t count_in_bars_;
};

void addNote(Instruments& world, InstrumentClip* clip, NoteRow* row, int32_t row_id, int32_t pos, int32_t length) {
	std::array<char, MODEL_STACK_MAX_SIZE> memory{};
	auto* stack = world.stack(memory)->addTimelineCounter(clip)->addNoteRow(row_id, row);
	CHECK(row->attemptNoteAdd(pos, length, 100, kNumProbabilityValues, Iterance{}, 0, stack, nullptr) != 0);
}

// A pad of the kit's row pressed ticks_left ticks before a bar's count-in ends and held for hold ticks: the row's
// notes, with a note at 48 already in it if with_note.
Notes kitPressedDuringTheCountIn(Instruments& world, bool reversed, bool with_note, int32_t ticks_left, int32_t hold) {
	KitClipView clip_view(world);
	std::array<char, MODEL_STACK_MAX_SIZE> memory{};
	if (reversed) {
		world.kit_clip->setSequenceDirectionMode(world.stack(memory)->addTimelineCounter(world.kit_clip),
		                                         SequenceDirection::REVERSE);
	}
	if (with_note) {
		addNote(world, world.kit_clip, world.row, 0, 48, 6);
	}
	CountIn count_in(world, world.kit_clip);
	CountIn::playUntilTicksLeft(ticks_left);
	holdAudition();
	Recording::play(hold);
	releaseAudition();
	Recording::play(1);
	return notesOf(world);
}
} // namespace

// The release of a pad whose press wasn't recorded leaves the row's notes alone: pressed during a count-in, before its
// last 100 ms, or before recording began. Before, it ended the note before it, lengthening that across the loop.
TEST(NoteRecordingTests, AReleaseWhosePressWasntRecordedLeavesTheNotesAlone) {
	for (bool reversed : {false, true}) {
		Instruments world;
		CHECK((kitPressedDuringTheCountIn(world, reversed, true, 3, 6) == Notes{{48, 6}}));
	}

	Instruments world;
	KitClipView clip_view(world);
	addNote(world, world.kit_clip, world.row, 0, 48, 6);
	{
		Recording recording(world);
		playbackHandler.recording = RecordingMode::OFF;
		Recording::play(10);
		holdAudition();
		Recording::play(3);
		playbackHandler.recording = RecordingMode::NORMAL;
		Recording::play(3);
		releaseAudition();
		Recording::play(1);
	}
	CHECK((notesOf(world) == Notes{{48, 6}}));
}

// In reverse, a long note held round the loop's end, which then wraps round the row's end, plays on the next loop, from
// where it starts, near the loop's start, round the loop's end to where it was released: before, the row never started
// it, as it looked for no note round the loop's end.
TEST(NoteRecordingTests, ALongNoteRecordedInReverseRoundTheLoopsEndPlays) {
	Instruments world;
	KitClipView clip_view(world);
	std::array<char, MODEL_STACK_MAX_SIZE> memory{};
	world.kit_clip->setSequenceDirectionMode(world.stack(memory)->addTimelineCounter(world.kit_clip),
	                                         SequenceDirection::REVERSE);
	Notes notes;
	std::array<bool, 3> playing{}; // Near the loop's start, past its end, and once it's ended
	{
		Recording recording(world);
		Recording::play(1);
		// Pressed on the step at 12 and held round the loop's end
		for (int32_t ticks = 0; clip_view.rowPos() != 12 && ticks < 200; ++ticks) {
			Recording::play(1);
		}
		holdAudition();
		Recording::play(30);
		releaseAudition();
		notes = notesOf(world);
		// The next loop
		int32_t k = 0;
		for (int32_t pos : {6, 85, 70}) {
			for (int32_t ticks = 0; clip_view.rowPos() != pos && ticks < 200; ++ticks) {
				Recording::play(1);
			}
			playing[k++] = world.row->sequenced;
		}
	}

	CHECK((notes == Notes{{78, 30}}));
	CHECK(playing[0]);
	CHECK(playing[1]);
	CHECK(!playing[2]);
}

// In reverse, a long note held round the loop's end and released inside itself, with no other note in its row, plays
// from where it starts, near the loop's start: before, the row, which wasn't playing it, stepped back from it to the
// note before it to look for the next note to start, found none and waited for the loop's end, past where the note
// starts.
TEST(NoteRecordingTests, ALongNoteRecordedInReverseAndReleasedInsideItselfPlays) {
	Instruments world;
	KitClipView clip_view(world);
	std::array<char, MODEL_STACK_MAX_SIZE> memory{};
	world.kit_clip->setSequenceDirectionMode(world.stack(memory)->addTimelineCounter(world.kit_clip),
	                                         SequenceDirection::REVERSE);
	Notes notes;
	std::array<bool, 3> playing{}; // Near the loop's start, past its end, and once it's ended
	{
		Recording recording(world);
		Recording::play(1);
		// Pressed just before the step at 12 and held round the loop's end, to just inside where the note ends
		for (int32_t ticks = 0; clip_view.rowPos() != 15 && ticks < 200; ++ticks) {
			Recording::play(1);
		}
		holdAudition();
		Recording::play(64);
		releaseAudition();
		notes = notesOf(world);
		int32_t k = 0;
		for (int32_t pos : {6, 85, 40}) {
			for (int32_t ticks = 0; clip_view.rowPos() != pos && ticks < 200; ++ticks) {
				Recording::play(1);
			}
			playing[k++] = world.row->sequenced;
		}
	}

	CHECK((notes == Notes{{44, 64}}));
	CHECK(playing[0]);
	CHECK(playing[1]);
	CHECK(!playing[2]);
}
