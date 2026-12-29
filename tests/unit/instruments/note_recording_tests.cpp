// Notes recorded from the clip view's audition pads while the song plays and records: the clip view's own handling
// (InstrumentClipView::auditionPadAction()) through to the clip's and its row's (InstrumentClip::recordNoteOn() and
// recordNoteOff(), NoteRow::recordNoteOff()), and what doubling the clip then makes of the row's notes.
#include "CppUTest/TestHarness.h"
#include "firmware_host.h"
#include "gui/menu_item/midi/latch.h"
#include "gui/ui/keyboard/keyboard_screen.h"
#include "gui/ui/ui.h"
#include "gui/views/instrument_clip_view.h"
#include "gui/views/view.h"
#include "heard_notes.h"
#include "hid/button.h"
#include "hid/buttons.h"
#include "hid/led/pad_leds.h"
#include "instruments.h"
#include "io/midi/midi_engine.h"
#include "model/note/note.h"
#include "model/settings/runtime_feature_settings.h"
#include "modulation/automation/auto_param.h"
#include "modulation/params/param_set.h"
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

namespace {
// A pad pressed, and recorded, while the row plays a long note recorded on the loop before.
struct PressOverAPlayingNote {
	bool row_was_playing = false; // As the pad was pressed
	bool press_sounded = false;   // Rather than auditioning silently, as a press does while the row plays its note
	bool row_still_playing = false;
};

PressOverAPlayingNote pressOverAPlayingNote(Instruments& world, KitClipView& clip_view, bool reversed) {
	std::array<char, MODEL_STACK_MAX_SIZE> memory{};
	if (reversed) {
		world.kit_clip->setSequenceDirectionMode(world.stack(memory)->addTimelineCounter(world.kit_clip),
		                                         SequenceDirection::REVERSE);
	}
	PressOverAPlayingNote press;
	Recording recording(world);
	Recording::play(1);
	// The long note, pressed just before the step at 0 (reversed, 84), then the press inside it on a later loop
	const std::pair<int32_t, int32_t> at = reversed ? std::pair{86, 64} : std::pair{94, 20};
	for (int32_t pos : {at.first, at.second}) {
		for (int32_t ticks = 0; clip_view.rowPos() != pos && ticks < 200; ++ticks) {
			Recording::play(1);
		}
		press.row_was_playing = world.row->sequenced;
		holdAudition();
		press.press_sounded =
		    !instrumentClipView.auditioningSilently && instrumentClipView.lastAuditionedVelocityOnScreen[kRowY] != 255;
		press.row_still_playing = world.row->sequenced;
		Recording::play(pos == at.first ? 40 : 3);
		releaseAudition();
	}
	return press;
}
} // namespace

// A pad pressed while the row plays a note, and recorded, replaces that note, so it's heard instead: the row stops the
// note it was playing. Before, the press auditioned silently, as it does for a press that isn't recorded, and the row's
// note then stopped when the note was cut, so neither was heard until the next loop.
TEST(NoteRecordingTests, APressRecordedOverAPlayingNoteSoundsInsteadOfIt) {
	for (bool reversed : {false, true}) {
		Instruments world;
		KitClipView clip_view(world);
		const PressOverAPlayingNote press = pressOverAPlayingNote(world, clip_view, reversed);

		CHECK(press.row_was_playing);
		CHECK(press.press_sounded);
		CHECK(!press.row_still_playing);
	}
}

namespace {
enum class Input : uint8_t { CLIP_VIEW, MIDI, KEYBOARD };

// A note played from the clip view's audition pads, MIDI input or the keyboard view, recorded or not, while its row
// plays a long note recorded on the loop before from the same input.
struct InputOverAPlayingNote {
	bool row_was_playing = false; // As the note was played
	bool note_sounded = false;    // The synth or the drum auditioning it
	bool row_still_playing = false;
	Notes notes;
};

// Presses or releases a note from the clip view's first audition pad, the keyboard view's first pad or MIDI input, on
// the kit's row or the synth.
void pressInput(Instruments& world, Input input, bool kit, bool on) {
	if (input == Input::CLIP_VIEW) {
		on ? holdAudition() : releaseAudition();
		return;
	}
	if (input == Input::KEYBOARD) {
		keyboardScreen.padAction(0, 0, on ? 100 : 0);
		return;
	}
	InstrumentClip* clip = kit ? world.kit_clip : world.synth_clip;
	bool thru = false;
	std::array<char, MODEL_STACK_MAX_SIZE> stack_memory{};
	auto* stack = world.stack(stack_memory)->addTimelineCounter(clip);
	if (kit) {
		world.kit->receivedNoteForDrum(stack, world.cable, on, 0, 36, 100, playbackHandler.shouldRecordNotesNow(),
		                               &thru, world.drum);
	}
	else {
		world.synth->receivedNote(stack, world.cable, on, 0, MIDIMatchType::CHANNEL, 60, 100,
		                          playbackHandler.shouldRecordNotesNow(), &thru);
	}
}

InputOverAPlayingNote inputOverAPlayingNote(Instruments& world, Input input, bool kit, bool reversed,
                                            bool recorded = true) {
	InstrumentClip* clip = kit ? world.kit_clip : world.synth_clip;
	std::array<char, MODEL_STACK_MAX_SIZE> memory{};
	if (reversed) {
		clip->setSequenceDirectionMode(world.stack(memory)->addTimelineCounter(clip), SequenceDirection::REVERSE);
	}
	world.song->setCurrentClip(clip);
	world.song->xZoom[NAVIGATION_CLIP] = 6;
	world.song->xScroll[NAVIGATION_CLIP] = 0;
	if (kit) {
		clip->yScroll = 0; // The kit's row on the audition pad pressed
	}
	deluge::gui::changeRootUI(input == Input::KEYBOARD ? static_cast<RootUI*>(&keyboardScreen)
	                                                   : static_cast<RootUI*>(&instrumentClipView));
	auto play = [&](bool on) { pressInput(world, input, kit, on); };
	// The row with notes: the kit's, or the synth's the note played made
	auto row = [&]() -> NoteRow* {
		for (int32_t i = 0; i < clip->noteRows.getNumElements(); ++i) {
			if (clip->noteRows.getElement(i)->notes.getNumElements() != 0) {
				return clip->noteRows.getElement(i);
			}
		}
		return nullptr;
	};

	InputOverAPlayingNote result;
	{
		Recording recording(world, clip);
		Recording::play(1);
		// The long note, played just before the step at 0 (reversed, 84), then the note inside it on the next loop
		const std::pair<int32_t, int32_t> at = reversed ? std::pair{86, 64} : std::pair{94, 20};
		for (int32_t pos : {at.first, at.second}) {
			for (int32_t ticks = 0; static_cast<int32_t>(clip->getLivePos() % 96) != pos && ticks < 300; ++ticks) {
				Recording::play(1);
			}
			if (pos == at.second && !recorded) {
				playbackHandler.recording = RecordingMode::OFF;
			}
			NoteRow* playing = row();
			result.row_was_playing = playing != nullptr && playing->sequenced;
			play(true);
			result.note_sounded = kit ? world.drum->auditioned : !world.synth->notesAuditioned.empty();
			result.row_still_playing = playing != nullptr && playing->sequenced;
			Recording::play(pos == at.first ? 40 : 3);
			play(false);
		}
		NoteRow* recorded = row();
		CHECK(recorded != nullptr);
		result.notes = notesOf(*recorded);
	}
	world.song->setCurrentClip(nullptr);
	firmware_host::showNoUI();
	return result;
}
} // namespace

// While recording, a note played from MIDI input into a synth or a kit, or from the keyboard view, while its row plays
// a note, replaces that note, as a pad pressed in the clip view does: the row stops its note, and the note played
// sounds and is recorded, cutting the row's note. Before, MIDI input and the keyboard view's synth ignored the note,
// which was neither heard nor recorded; the keyboard view's kit goes through the clip view's pads, which already did.
TEST(NoteRecordingTests, ANoteRecordedFromMIDIOrTheKeyboardOverAPlayingNoteSoundsInsteadOfIt) {
	for (Input input : {Input::MIDI, Input::KEYBOARD}) {
		for (bool kit : {false, true}) {
			for (bool reversed : {false, true}) {
				Instruments world;
				const InputOverAPlayingNote result = inputOverAPlayingNote(world, input, kit, reversed);

				CHECK(result.row_was_playing);
				CHECK(result.note_sounded);
				CHECK(!result.row_still_playing);
				CHECK((result.notes == (reversed ? Notes{{57, 3}, {60, 24}} : Notes{{0, 24}, {24, 3}})));
			}
		}
	}
}

// While not recording too, a note played from the clip view's audition pads, MIDI input or the keyboard view while its
// row plays a note replaces that note, so what's played is always heard: the row stops its note, and the note played
// sounds, recording nothing. Before, the clip view's pads auditioned silently, not to override the row's note, and MIDI
// input and the keyboard view's synth ignored the note.
TEST(NoteRecordingTests, ANotePlayedOverAPlayingNoteWhileNotRecordingSoundsInsteadOfIt) {
	for (Input input : {Input::CLIP_VIEW, Input::MIDI, Input::KEYBOARD}) {
		for (bool kit : {false, true}) {
			for (bool reversed : {false, true}) {
				Instruments world;
				const InputOverAPlayingNote result = inputOverAPlayingNote(world, input, kit, reversed, false);

				CHECK(result.row_was_playing);
				CHECK(result.note_sounded);
				CHECK(!result.row_still_playing);
				CHECK((result.notes == (reversed ? Notes{{44, 40}} : Notes{{0, 40}})));
			}
		}
	}
}

namespace {
// A note recorded on the kit's row, pressed when the row plays at and held for hold ticks, in a clip playing forward or
// in reverse: the row's notes once it's released, and whether the row plays a note then and on the next loop.
struct HeldRoundTheLoop {
	Notes notes;
	bool droning = false;
	std::array<bool, 3> playing{}; // As it's released, and a third and two thirds into the next loop
};

HeldRoundTheLoop holdRoundTheLoop(Instruments& world, bool reversed, int32_t at, int32_t hold) {
	KitClipView clip_view(world);
	std::array<char, MODEL_STACK_MAX_SIZE> memory{};
	if (reversed) {
		world.kit_clip->setSequenceDirectionMode(world.stack(memory)->addTimelineCounter(world.kit_clip),
		                                         SequenceDirection::REVERSE);
	}
	HeldRoundTheLoop result;
	Recording recording(world);
	Recording::play(1);
	for (int32_t ticks = 0; clip_view.rowPos() != at && ticks < 200; ++ticks) {
		Recording::play(1);
	}
	holdAudition();
	Recording::play(hold);
	releaseAudition();
	result.notes = notesOf(world);
	result.droning = world.row->isDroning(world.kit_clip->loopLength);
	result.playing[0] = world.row->sequenced;
	Recording::play(32);
	result.playing[1] = world.row->sequenced;
	Recording::play(32);
	result.playing[2] = world.row->sequenced;
	return result;
}
} // namespace

// A note held while recording until the playhead comes round to its start again becomes a drone, as long as its row,
// which the row keeps playing once the pad is released: before, its length wrapped round the loop, leaving a short
// note. Pressed just before a step, it reaches its start a loop after the step; pressed just after one, which
// quantizing moves its start back to, a loop after the step too, sooner after the press. Released before then, it's an
// ordinary note.
TEST(NoteRecordingTests, ANoteHeldRoundTheLoopToItsStartBecomesADrone) {
	for (bool reversed : {false, true}) {
		// Pressed 2 ticks before the step at 12 (reversed, 84), and 2 ticks after it
		const int32_t early = reversed ? 86 : 10;
		const int32_t late = reversed ? 82 : 14;
		for (auto [at, hold] : {std::pair{early, 100}, std::pair{early, 98}, std::pair{late, 94}}) {
			Instruments world;
			const HeldRoundTheLoop result = holdRoundTheLoop(world, reversed, at, hold);

			CHECK((result.notes == Notes{{0, 96}}));
			CHECK(result.droning);
			CHECK(result.playing[0]);
			CHECK(result.playing[1]);
			CHECK(result.playing[2]);
		}

		Instruments world;
		const HeldRoundTheLoop result = holdRoundTheLoop(world, reversed, early, 95);

		CHECK(!result.droning);
		LONGS_EQUAL(1, result.notes.size());
		LONGS_EQUAL(95, result.notes[0].second);
	}
}

namespace {
// A note recorded into the synth from the clip view's audition pads, MIDI input or the keyboard view, pressed just
// before the step at 12 (reversed, 84) and held round the loop to its start: whether its row drones, and whether the
// synth is still playing the note as the pad is released and a few ticks later, before the loop comes round.
struct SynthHeldRoundTheLoop {
	bool droning = false;
	std::array<bool, 2> sounding{};
};

SynthHeldRoundTheLoop synthHeldRoundTheLoop(Instruments& world, Input input, bool reversed) {
	InstrumentClip* clip = world.synth_clip;
	std::array<char, MODEL_STACK_MAX_SIZE> memory{};
	if (reversed) {
		clip->setSequenceDirectionMode(world.stack(memory)->addTimelineCounter(clip), SequenceDirection::REVERSE);
	}
	world.song->setCurrentClip(clip);
	world.song->xZoom[NAVIGATION_CLIP] = 6;
	world.song->xScroll[NAVIGATION_CLIP] = 0;
	deluge::gui::changeRootUI(input == Input::KEYBOARD ? static_cast<RootUI*>(&keyboardScreen)
	                                                   : static_cast<RootUI*>(&instrumentClipView));
	SynthHeldRoundTheLoop result;
	{
		Recording recording(world, clip);
		Recording::play(1);
		const int32_t at = reversed ? 86 : 10;
		for (int32_t ticks = 0; static_cast<int32_t>(clip->getLivePos() % 96) != at && ticks < 300; ++ticks) {
			Recording::play(1);
		}
		pressInput(world, input, false, true);
		Recording::play(100);
		pressInput(world, input, false, false);
		NoteRow* row = nullptr;
		for (int32_t i = 0; i < clip->noteRows.getNumElements(); ++i) {
			if (clip->noteRows.getElement(i)->notes.getNumElements() != 0) {
				row = clip->noteRows.getElement(i);
			}
		}
		CHECK(row != nullptr);
		result.droning = row->isDroning(clip->loopLength);
		result.sounding[0] = world.synth->arpeggiator.notes.getNumElements() != 0;
		Recording::play(4);
		result.sounding[1] = world.synth->arpeggiator.notes.getNumElements() != 0;
	}
	world.song->setCurrentClip(nullptr);
	firmware_host::showNoUI();
	return result;
}
} // namespace

// A note held into the synth round the loop to its start keeps sounding as a drone once released, whether it came from
// the clip view's audition pads, MIDI input or the keyboard view. Before, the keyboard view stopped the synth's note
// before recording the release that made it a drone, so the drone was silent until the loop came round.
TEST(NoteRecordingTests, ASynthNoteHeldRoundTheLoopFromAnyInputKeepsSoundingAsADrone) {
	for (Input input : {Input::CLIP_VIEW, Input::MIDI, Input::KEYBOARD}) {
		for (bool reversed : {false, true}) {
			Instruments world;
			const SynthHeldRoundTheLoop result = synthHeldRoundTheLoop(world, input, reversed);

			CHECK(result.droning);
			CHECK(result.sounding[0]);
			CHECK(result.sounding[1]);
		}
	}
}

// A note played in the last 100 ms of a count-in is recorded at the clip's start, where the count-in ends, in a clip
// with notes as in an empty one: before, only the linear recording of an empty clip took it, so in a clip with notes
// it was lost. It's as long as it's held past the count-in, as for an empty clip.
TEST(NoteRecordingTests, ANotePlayedJustBeforeACountInEndsIsRecordedAtTheClipsStart) {
	{
		Instruments world;
		CHECK((kitPressedDuringTheCountIn(world, false, false, 1, 6) == Notes{{0, 5}}));
	}
	for (bool reversed : {false, true}) {
		Instruments world;
		const Notes notes = kitPressedDuringTheCountIn(world, reversed, true, 1, 6);

		CHECK((notes == (reversed ? Notes{{48, 6}, {91, 5}} : Notes{{0, 5}, {48, 6}})));
	}

	// MIDI input into a synth
	Instruments world;
	world.song->setCurrentClip(world.synth_clip);
	std::array<char, MODEL_STACK_MAX_SIZE> memory{};
	NoteRow* row =
	    world.synth_clip->getOrCreateNoteRowForYNote(60, world.stack(memory)->addTimelineCounter(world.synth_clip))
	        ->getNoteRow();
	addNote(world, world.synth_clip, row, 60, 48, 6);
	{
		CountIn count_in(world, world.synth_clip);
		CountIn::playUntilTicksLeft(1);
		auto midi = [&](bool on) {
			bool thru = false;
			std::array<char, MODEL_STACK_MAX_SIZE> stack_memory{};
			world.synth->receivedNote(world.stack(stack_memory)->addTimelineCounter(world.synth_clip), world.cable, on,
			                          0, MIDIMatchType::CHANNEL, 60, 100, playbackHandler.shouldRecordNotesNow(),
			                          &thru);
		};
		midi(true);
		Recording::play(6);
		midi(false);
		Recording::play(1);
		CHECK((notesOf(*row) == Notes{{0, 5}, {48, 6}}));
	}
	world.song->setCurrentClip(nullptr);
}

namespace {
bool playingReversed(Instruments& world) {
	std::array<char, MODEL_STACK_MAX_SIZE> memory{};
	return world.stack(memory)
	    ->addTimelineCounter(world.kit_clip)
	    ->addNoteRow(0, world.row)
	    ->isCurrentlyPlayingReversed();
}

struct PingpongPress {
	Notes notes;
	bool droning = false;
	bool row_was_playing = false; // As the pad was pressed
	bool press_sounded = false;   // Rather than auditioning silently
	bool row_still_playing = false;
};

// The kit's clip playing ping-pong, with notes at 12 and 78 and any others given, and the row's pad pressed when the
// row is next at press_at, on its forward pass or, if back, on its way back, and held for hold ticks.
PingpongPress pingpongPress(Instruments& world, bool back, int32_t press_at, int32_t hold,
                            std::initializer_list<std::pair<int32_t, int32_t>> others = {}) {
	KitClipView clip_view(world);
	std::array<char, MODEL_STACK_MAX_SIZE> memory{};
	world.kit_clip->setSequenceDirectionMode(world.stack(memory)->addTimelineCounter(world.kit_clip),
	                                         SequenceDirection::PINGPONG);
	addNote(world, world.kit_clip, world.row, 0, 12, 6);
	addNote(world, world.kit_clip, world.row, 0, 78, 6);
	for (auto [pos, length] : others) {
		addNote(world, world.kit_clip, world.row, 0, pos, length);
	}
	PingpongPress press;
	Recording recording(world);
	Recording::play(1);
	for (int32_t ticks = 0; (clip_view.rowPos() != press_at || playingReversed(world) != back) && ticks < 400;
	     ++ticks) {
		Recording::play(1);
	}
	press.row_was_playing = world.row->sequenced;
	holdAudition();
	press.press_sounded =
	    !instrumentClipView.auditioningSilently && instrumentClipView.lastAuditionedVelocityOnScreen[kRowY] != 255;
	press.row_still_playing = world.row->sequenced;
	Recording::play(hold);
	releaseAudition();
	press.notes = notesOf(world);
	press.droning = world.row->isDroning(world.kit_clip->loopLength);
	return press;
}
} // namespace

// Playing ping-pong, every note plays both ways: going forward from its start to its end, then coming back from its
// end to its start. A note recorded within one pass is as long as its pad was held, from where the press placed it,
// as playing forward or in reverse records it, and replaces the notes it covers. With recording quantized, to eighths
// here, its far end, which starts it on the other pass, rounds to the nearest step too, so it starts on a step both
// ways.
TEST(NoteRecordingTests, ANoteRecordedPlayingPingpongWithinAPassLastsAsLongAsItWasHeld) {
	{
		// Forward from 24 to the release at 39, rounded to 36: the note at 30 is replaced
		Instruments world;
		CHECK((pingpongPress(world, false, 24, 15, {{30, 4}}).notes == Notes{{12, 6}, {24, 12}, {78, 6}}));
	}
	// Back from 48 to the release at 37, rounded to 36: the note at 40 is replaced, and the note at 32 cut back to
	// before it
	Instruments world;
	CHECK((pingpongPress(world, true, 48, 11, {{32, 6}, {40, 4}}).notes == Notes{{12, 6}, {32, 4}, {36, 12}, {78, 6}}));
}

// Held round a turnaround, a note covers every step the playhead passed while its pad was held: from where it was
// pressed to the turnaround, and on back past the press if it got there, to where it was released, rounded to the
// nearest step, or halfway, to the later one, as a press is. It replaces the notes there: their sound was taken by the
// press's. It starts again at the turnaround, as any note ending there does.
TEST(NoteRecordingTests, ANoteHeldRoundAPingpongTurnaroundCoversTheStepsPassed) {
	{
		// From 84 to the end and back to 94, rounded to the end: 84 to the end, replacing the note at 90
		Instruments world;
		CHECK((pingpongPress(world, false, 84, 14, {{90, 3}}).notes == Notes{{12, 6}, {78, 6}, {84, 12}}));
	}
	{
		// Back to 83, rounded to 84, short of the note at 78
		Instruments world;
		CHECK((pingpongPress(world, false, 84, 25).notes == Notes{{12, 6}, {78, 6}, {84, 12}}));
	}
	{
		// Back to 78, halfway, rounded on to 72: the note at 78 is replaced
		Instruments world;
		CHECK((pingpongPress(world, false, 84, 30).notes == Notes{{12, 6}, {72, 24}}));
	}
	{
		// The turnaround at the start: back from 24 to it, then forward to 6, halfway, rounded on to 12. The note at
		// 12 is replaced.
		Instruments world;
		CHECK((pingpongPress(world, true, 24, 30).notes == Notes{{0, 24}, {78, 6}}));
	}
	// Forward on to 32, rounded to 36
	Instruments world;
	CHECK((pingpongPress(world, true, 24, 56).notes == Notes{{0, 36}, {78, 6}}));
}

// Playing ping-pong too, a note held for the row's length becomes a drone, which keeps sounding round both turnarounds,
// and is the only note left. Held a tick less, it's the steps passed: from 48 to the end and back to 49, rounded to 48.
TEST(NoteRecordingTests, ANoteHeldForAPingpongRowsLengthBecomesADrone) {
	{
		Instruments world;
		const PingpongPress press = pingpongPress(world, false, 48, 96);

		CHECK((press.notes == Notes{{0, 96}}));
		CHECK(press.droning);
	}
	Instruments world;
	CHECK((pingpongPress(world, false, 48, 95).notes == Notes{{12, 6}, {48, 48}}));
}

// A pad pressed while a ping-pong row plays one of its notes sounds instead of it, on either pass, as it does playing
// forward or in reverse: the row stops its note.
TEST(NoteRecordingTests, APressOverANotePlayingPingpongSoundsInsteadOfIt) {
	for (bool back : {false, true}) {
		Instruments world;
		const PingpongPress press = pingpongPress(world, back, 81, 3);

		CHECK(press.row_was_playing);
		CHECK(press.press_sounded);
		CHECK(!press.row_still_playing);
	}
}

namespace {
// What happens next to the synth's note from MIDI input, or to its sustain pedal (CC 64), on the synth's channel.
// LATCH presses the triplets button, which latches the synth's sustain as Latch + Triplets has it.
enum class Input64 : uint8_t { PRESS, RELEASE, PEDAL_DOWN, PEDAL_UP, LATCH };

// Notes recorded into the synth from the input, MIDI unless said, playing its clip forward from the step at 12: each
// event comes so many ticks after the one before. The synth's row's notes, once they're all done. MIDI > Latch > Mode
// is Hold Note Off, unless said, while they're recorded.
Notes recordedWithThePedal(Instruments& world, std::initializer_list<std::pair<int32_t, Input64>> events,
                           Input from = Input::MIDI, MIDILatchMode mode = MIDILatchMode::HOLD_NOTE_OFF) {
	const MIDILatchMode saved_mode = midiEngine.midiLatchMode;
	midiEngine.midiLatchMode = mode;
	InstrumentClip* clip = world.synth_clip;
	world.song->setCurrentClip(clip);
	world.song->xZoom[NAVIGATION_CLIP] = 6;
	world.song->xScroll[NAVIGATION_CLIP] = 0;
	deluge::gui::changeRootUI(from == Input::KEYBOARD ? static_cast<RootUI*>(&keyboardScreen)
	                                                  : static_cast<RootUI*>(&instrumentClipView));
	Notes notes;
	{
		Recording recording(world, clip);
		Recording::play(1);
		for (int32_t ticks = 0; static_cast<int32_t>(clip->getLivePos() % 96) != 12 && ticks < 300; ++ticks) {
			Recording::play(1);
		}
		for (auto [ticks, input] : events) {
			Recording::play(ticks);
			if (input == Input64::PRESS || input == Input64::RELEASE) {
				pressInput(world, from, false, input == Input64::PRESS);
				continue;
			}
			if (input == Input64::LATCH) {
				Buttons::buttonAction(deluge::hid::button::TRIPLETS, true, false);
				Buttons::buttonAction(deluge::hid::button::TRIPLETS, false, false);
				continue;
			}
			bool thru = false;
			std::array<char, MODEL_STACK_MAX_SIZE> stack_memory{};
			world.synth->receivedCC(world.stack(stack_memory)->addTimelineCounter(clip), world.cable,
			                        MIDIMatchType::CHANNEL, 0, 64, input == Input64::PEDAL_DOWN ? 127 : 0, &thru);
		}
		for (int32_t i = 0; i < clip->noteRows.getNumElements(); ++i) {
			if (clip->noteRows.getElement(i)->notes.getNumElements() != 0) {
				notes = notesOf(*clip->noteRows.getElement(i));
			}
		}
	}
	world.song->setCurrentClip(nullptr);
	firmware_host::showNoUI();
	midiEngine.midiLatchMode = saved_mode;
	return notes;
}
// The synth's latch parameter, as its clip holds it.
AutoParam& latchOf(Instruments& world) {
	return world.synth_clip->paramManager.getSequencerParamSet()->params[params::SEQUENCER_LATCH];
}
} // namespace

// The MIDI menu's item, which menus.cpp defines without declaring.
namespace deluge::gui {
// NOLINTNEXTLINE(readability-identifier-naming,cppcoreguidelines-avoid-non-const-global-variables)
extern menu_item::midi::LatchMode midi_latch_mode_menu;
} // namespace deluge::gui

// A note recorded from MIDI input into a synth while its sustain pedal is down lasts until the pedal's release, as it
// sounds, not just as long as its key was held: before, the key's release ended it, and only the sound went on. A note
// whose key is released after the pedal, or with no pedal, lasts as long as its key was held, as before.
TEST(NoteRecordingTests, ANoteRecordedWhileTheSustainPedalIsDownLastsUntilThePedalsRelease) {
	using enum Input64;
	{
		Instruments world;
		CHECK((recordedWithThePedal(world, {{0, PEDAL_DOWN}, {0, PRESS}, {10, RELEASE}, {20, PEDAL_UP}})
		       == Notes{{12, 30}}));
	}
	{
		Instruments world;
		CHECK((recordedWithThePedal(world, {{0, PEDAL_DOWN}, {0, PRESS}, {20, PEDAL_UP}, {10, RELEASE}})
		       == Notes{{12, 30}}));
	}
	{
		Instruments world;
		CHECK((recordedWithThePedal(world, {{0, PRESS}, {10, RELEASE}, {20, PEDAL_DOWN}, {10, PEDAL_UP}})
		       == Notes{{12, 10}}));
	}
}

// A key struck again while the sustain pedal holds its note ends that note there, as re-striking a held key does, and
// the new note lasts until the pedal's release.
TEST(NoteRecordingTests, ANoteStruckAgainWhileTheSustainPedalHoldsItEndsThere) {
	using enum Input64;
	Instruments world;
	CHECK((recordedWithThePedal(world,
	                            {{0, PEDAL_DOWN}, {0, PRESS}, {6, RELEASE}, {18, PRESS}, {6, RELEASE}, {18, PEDAL_UP}})
	       == Notes{{12, 24}, {36, 24}}));
}

// The same for notes played on the clip view's audition pads and in the keyboard view: the pedal holds their notes on
// past their pads' release, and the recording takes the note-off from the pedal's release, or from the pad struck
// again.
TEST(NoteRecordingTests, ANoteRecordedFromThePadsWhileTheSustainPedalIsDownLastsUntilThePedalsRelease) {
	using enum Input64;
	for (Input from : {Input::CLIP_VIEW, Input::KEYBOARD}) {
		{
			Instruments world;
			CHECK((recordedWithThePedal(world, {{0, PEDAL_DOWN}, {0, PRESS}, {10, RELEASE}, {20, PEDAL_UP}}, from)
			       == Notes{{12, 30}}));
		}
		{
			Instruments world;
			CHECK((recordedWithThePedal(world, {{0, PRESS}, {10, RELEASE}, {20, PEDAL_DOWN}, {10, PEDAL_UP}}, from)
			       == Notes{{12, 10}}));
		}
		{
			Instruments world;
			CHECK((
			    recordedWithThePedal(
			        world, {{0, PEDAL_DOWN}, {0, PRESS}, {6, RELEASE}, {18, PRESS}, {6, RELEASE}, {18, PEDAL_UP}}, from)
			    == Notes{{12, 24}, {36, 24}}));
		}
	}
}

// The triplets button latching the synth's sustain (Latch + Triplets) holds a recorded note until it lets go, as the
// pedal does, whether it's played from MIDI input, the audition pads or the keyboard view.
TEST(NoteRecordingTests, ANoteRecordedWhileTheTripletsButtonLatchesSustainLastsUntilItLetsGo) {
	using enum Input64;
	const uint32_t action = runtimeFeatureSettings.get(RuntimeFeatureSettingType::TripletsButtonAction);
	runtimeFeatureSettings.set(RuntimeFeatureSettingType::TripletsButtonAction,
	                           static_cast<uint32_t>(RuntimeFeatureStateTripletsButton::LatchThenTriplets));
	for (Input from : {Input::MIDI, Input::CLIP_VIEW, Input::KEYBOARD}) {
		Instruments world;
		const Notes notes = recordedWithThePedal(world, {{0, LATCH}, {0, PRESS}, {10, RELEASE}, {20, LATCH}}, from);
		CHECK((notes == Notes{{12, 30}}));
		CHECK_FALSE(world.synth->sustainPedalDown);
	}
	runtimeFeatureSettings.set(RuntimeFeatureSettingType::TripletsButtonAction, action);
}

// With MIDI > Latch > Mode at Record Automation, for now, a note recorded while the sustain pedal, or the triplets
// button's latch, holds it on is as long as its key was held, as before there was a mode: only Hold Note Off has it
// last until the sustain lets go.
TEST(NoteRecordingTests, AtRecordAutomationANoteRecordedWhileTheSustainIsDownIsAsLongAsItsKey) {
	using enum Input64;
	const uint32_t action = runtimeFeatureSettings.get(RuntimeFeatureSettingType::TripletsButtonAction);
	runtimeFeatureSettings.set(RuntimeFeatureSettingType::TripletsButtonAction,
	                           static_cast<uint32_t>(RuntimeFeatureStateTripletsButton::LatchThenTriplets));
	for (Input from : {Input::MIDI, Input::CLIP_VIEW, Input::KEYBOARD}) {
		{
			Instruments world;
			CHECK((recordedWithThePedal(world, {{0, PEDAL_DOWN}, {0, PRESS}, {10, RELEASE}, {20, PEDAL_UP}}, from,
			                            MIDILatchMode::RECORD_AUTOMATION)
			       == Notes{{12, 10}}));
		}
		{
			Instruments world;
			CHECK((recordedWithThePedal(world, {{0, LATCH}, {0, PRESS}, {10, RELEASE}, {20, LATCH}}, from,
			                            MIDILatchMode::RECORD_AUTOMATION)
			       == Notes{{12, 10}}));
		}
	}
	runtimeFeatureSettings.set(RuntimeFeatureSettingType::TripletsButtonAction, action);
}

// At Hold Note Off the sustain pedal holds the recorded notes on, and records nothing else: none of the clip's
// parameters gets automation from it.
TEST(NoteRecordingTests, AtHoldNoteOffThePedalRecordsNoAutomation) {
	using enum Input64;
	Instruments world;
	CHECK(
	    (recordedWithThePedal(world, {{0, PEDAL_DOWN}, {0, PRESS}, {10, RELEASE}, {20, PEDAL_UP}}) == Notes{{12, 30}}));
	ParamManager& params = world.synth_clip->paramManager;
	for (auto* summary = params.summaries; summary != params.paramCollectionsEnd(); ++summary) {
		CHECK_FALSE(summary->containsAutomation());
	}
}

// At Record Automation, the sustain pedal, or the triplets button's latch, is recorded into the synth's clip as its
// latch parameter's automation: on from the pedal's press until its release, and off around it.
TEST(NoteRecordingTests, AtRecordAutomationThePedalIsRecordedAsTheLatchsAutomation) {
	using enum Input64;
	const uint32_t action = runtimeFeatureSettings.get(RuntimeFeatureSettingType::TripletsButtonAction);
	runtimeFeatureSettings.set(RuntimeFeatureSettingType::TripletsButtonAction,
	                           static_cast<uint32_t>(RuntimeFeatureStateTripletsButton::LatchThenTriplets));
	for (auto [down, up] : {std::pair{PEDAL_DOWN, PEDAL_UP}, {LATCH, LATCH}}) {
		Instruments world;
		recordedWithThePedal(world, {{0, down}, {20, up}}, Input::MIDI, MIDILatchMode::RECORD_AUTOMATION);
		AutoParam& latch = latchOf(world);
		const int32_t length = world.synth_clip->loopLength;
		CHECK(latch.isAutomated());
		LONGS_EQUAL(-2147483648, latch.getValueAtPos(6, length));
		LONGS_EQUAL(2147483647, latch.getValueAtPos(12, length));
		LONGS_EQUAL(2147483647, latch.getValueAtPos(31, length));
		LONGS_EQUAL(-2147483648, latch.getValueAtPos(32, length));
		LONGS_EQUAL(-2147483648, latch.getValueAtPos(40, length));
	}
	runtimeFeatureSettings.set(RuntimeFeatureSettingType::TripletsButtonAction, action);
}

// Not recording, the pedal holds the synth's notes on and leaves its latch parameter alone, so a song saved while it's
// down doesn't keep it on.
TEST(NoteRecordingTests, AtRecordAutomationThePedalLeavesTheLatchAloneWhenNotRecording) {
	Instruments world;
	const MIDILatchMode saved_mode = midiEngine.midiLatchMode;
	midiEngine.midiLatchMode = MIDILatchMode::RECORD_AUTOMATION;
	bool thru = false;
	std::array<char, MODEL_STACK_MAX_SIZE> stack_memory{};
	world.synth->receivedCC(world.stack(stack_memory)->addTimelineCounter(world.synth_clip), world.cable,
	                        MIDIMatchType::CHANNEL, 0, 64, 127, &thru);
	CHECK_TRUE(world.synth->sustainPedalDown);
	CHECK_FALSE(latchOf(world).isAutomated());
	LONGS_EQUAL(-2147483648, latchOf(world).getCurrentValue());
	midiEngine.midiLatchMode = saved_mode;
}

// What each mode records the pedal as plays back the same: Hold Note Off lengthens the recorded note to the pedal's
// release, while Record Automation keeps the note as it was played and records the pedal as the latch parameter's
// automation, which holds the note on until the same point. The latch's automation plays whichever mode is set then.
TEST(NoteRecordingTests, EachLatchModesRecordingOfThePedalPlaysBackTheSame) {
	using enum Input64;
	std::vector<double> offs;
	for (MIDILatchMode mode : {MIDILatchMode::HOLD_NOTE_OFF, MIDILatchMode::RECORD_AUTOMATION}) {
		Instruments world;
		const Notes notes = recordedWithThePedal(world, {{0, PEDAL_DOWN}, {0, PRESS}, {10, RELEASE}, {20, PEDAL_UP}},
		                                         Input::MIDI, mode);
		CHECK((notes == (mode == MIDILatchMode::HOLD_NOTE_OFF ? Notes{{12, 30}} : Notes{{12, 10}})));
		heard_notes::Listener listener({{"", world.synth}});
		world.song->setCurrentClip(world.synth_clip);
		deluge::gui::view.setActiveModControllableTimelineCounter(world.synth_clip);
		{
			heard_notes::Playing playing(world, world.synth_clip, listener);
			playing.play(60);
		}
		deluge::gui::view.setActiveModControllableTimelineCounter(nullptr);
		world.song->setCurrentClip(nullptr);
		LONGS_EQUAL(1, listener.heard.size());
		DOUBLES_EQUAL(12, listener.heard[0].on, 0.5);
		offs.push_back(listener.heard[0].off);
	}
	DOUBLES_EQUAL(42, offs[0], 0.5);
	DOUBLES_EQUAL(offs[0], offs[1], 0.5);
}

// MIDI > Latch > Mode shows the latch mode, offers Record Automation (AUTO) and Hold Note Off (HOLD), and sets the mode
// it's turned to.
TEST(NoteRecordingTests, TheMIDILatchMenusModeSetsTheLatchMode) {
	using deluge::gui::midi_latch_mode_menu;
	using OptType = deluge::gui::menu_item::Selection::OptType;
	const MIDILatchMode saved_mode = midiEngine.midiLatchMode;
	auto options = midi_latch_mode_menu.getOptions(OptType::FULL);
	CHECK_EQUAL(2, options.size());
	CHECK(options[0] == "Record Automation");
	CHECK(options[1] == "Hold Note Off");
	options = midi_latch_mode_menu.getOptions(OptType::SHORT);
	CHECK(options[0] == "AUTO");
	CHECK(options[1] == "HOLD");

	midiEngine.midiLatchMode = MIDILatchMode::HOLD_NOTE_OFF;
	midi_latch_mode_menu.readCurrentValue();
	CHECK(midi_latch_mode_menu.getValue<MIDILatchMode>() == MIDILatchMode::HOLD_NOTE_OFF);
	midi_latch_mode_menu.setValue(MIDILatchMode::RECORD_AUTOMATION);
	midi_latch_mode_menu.writeCurrentValue();
	CHECK(midiEngine.midiLatchMode == MIDILatchMode::RECORD_AUTOMATION);
	midiEngine.midiLatchMode = saved_mode;
}
