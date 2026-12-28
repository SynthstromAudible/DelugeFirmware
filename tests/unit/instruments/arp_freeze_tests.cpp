// The arp freeze (FREEZE on the arpeggiator's pattern menu): a clip's notes going through its arpeggiator are replaced
// by the notes the arpeggiator plays, and the arpeggiator is switched off, as one undoable action
// (model/clip/arp_freeze.cpp). Each test freezes a clip as the menu does: the Freeze item's select opens its
// confirmation (context_menu::FreezeArp), whose select freezes, leaves the sound editor and shows a popup.
#include "CppUTest/TestHarness.h"
#include "firmware_host.h"
#include "gui/context_menu/freeze_arp.h"
#include "gui/menu_item/arpeggiator/freeze.h"
#include "gui/ui/sound_editor.h"
#include "gui/ui/ui.h"
#include "gui/views/instrument_clip_view.h"
#include "gui/views/view.h"
#include "hid/button.h"
#include "hid/buttons.h"
#include "instruments.h"
#include "model/action/action_logger.h"
#include "model/clip/arp_freeze.h"
#include "model/clip/clip_instance.h"
#include "model/note/note.h"
#include "model/sync.h"
#include <algorithm>
#include <array>
#include <map>
#include <numeric>
#include <string>
#include <utility>
#include <vector>

// The Freeze item at the end of the arpeggiator's pattern menu, which menus.cpp defines without declaring.
namespace deluge::gui {
// NOLINTBEGIN(readability-identifier-naming,cppcoreguidelines-avoid-non-const-global-variables)
extern menu_item::arpeggiator::Freeze arp_freeze_menu;
// NOLINTEND(readability-identifier-naming,cppcoreguidelines-avoid-non-const-global-variables)
} // namespace deluge::gui

TEST_GROUP(ArpFreezeTests){};

namespace {
// A 16th at the tests' tick resolution, and a bar of 16 of them.
constexpr int32_t kStep = 24;
constexpr int32_t kBar = 16 * kStep;
constexpr int32_t kC = 60;
constexpr int32_t kE = 64;
constexpr int32_t kG = 67;
// The arp gate the tests' clips have: about 42% (the emulator tests' fixture synth's).
constexpr int32_t kGate = static_cast<int32_t>(0xEB851EA5);

using Span = std::pair<int32_t, int32_t>; // A note's position and length
using Notes = std::map<int32_t, std::vector<Span>>;
using Spans = std::vector<Span>;

void press(deluge::hid::Button b) {
	Buttons::buttonAction(b, true, false);
	Buttons::buttonAction(b, false, false);
}

// How long an arp note of the given period lasts at the gate: the gate is checked once per tick, 1/16 of a tick before
// the next tick, so the note ends at the first tick whose check has passed the gate's threshold (rounded down). If
// none does, it lasts until the next note starts.
int32_t gateTicks(int32_t period, int32_t gate = kGate) {
	const uint32_t threshold = (static_cast<uint32_t>(gate) + 0x80000000U) >> 8;
	for (int32_t k = 0; k < period; ++k) {
		if (((static_cast<uint64_t>((16 * k) + 15)) << 20) / static_cast<uint64_t>(period) >= threshold) {
			return std::max(k, 1);
		}
	}
	return period;
}

// C, E and G held all the time, the arp going up over 2 octaves: a note each period, cycling C E G C' E' G'.
Notes fullChord(int32_t period, int32_t length = kBar,
                std::vector<int32_t> keys = {kC, kE, kG, kC + 12, kE + 12, kG + 12}, int32_t gate = kGate) {
	Notes notes;
	int32_t i = 0;
	for (int32_t pos = 0; pos < length; pos += period, ++i) {
		notes[keys[i % keys.size()]].emplace_back(pos, std::min(gateTicks(period, gate), length - pos));
	}
	return notes;
}

// When a note of a row sounds while the clip plays: the row loops at its length, and on the passes it plays
// backwards a note sounds from its end to its start.
Spans soundingWindows(Span note, int32_t rowLength, SequenceDirection direction, int32_t renderLength) {
	Spans windows;
	for (int32_t i = 0; i < renderLength / rowLength; ++i) {
		const bool reversed =
		    direction == SequenceDirection::REVERSE || (direction == SequenceDirection::PINGPONG && i % 2 == 1);
		const int32_t start = (i * rowLength) + (reversed ? rowLength - note.first - note.second : note.first);
		windows.emplace_back(start, start + note.second);
	}
	return windows;
}

std::vector<int32_t> starts(Notes const& notes, std::vector<int32_t> const& keys) {
	std::vector<int32_t> out;
	for (int32_t key : keys) {
		auto it = notes.find(key);
		if (it != notes.end()) {
			for (auto const& [pos, length] : it->second) {
				out.push_back(pos);
			}
		}
	}
	std::ranges::sort(out);
	return out;
}

// A song with the instruments' synth (or another clip) set up as the tests freeze it: one bar, its arpeggiator on, up
// over 2 octaves in 16ths, at the tests' gate.
class Freezing {
public:
	Instruments world;
	InstrumentClip* clip;

	explicit Freezing(InstrumentClip* (*choose)(Instruments&) = nullptr)
	    : clip(choose != nullptr ? choose(world) : world.synth_clip) {
		clip->loopLength = kBar;
		ArpeggiatorSettings& arp = clip->arpSettings;
		arp.preset = ArpPreset::UP;
		arp.mode = ArpMode::ARP;
		arp.noteMode = ArpNoteMode::UP;
		arp.octaveMode = ArpOctaveMode::UP;
		// Over 2 octaves; a kit's over 1, as its keys are rows (an octave up is 12 rows up)
		arp.numOctaves = clip->output->type == OutputType::KIT ? 1 : 2;
		// A 16th: the song's sync levels are relative to its tick resolution
		arp.syncLevel = static_cast<SyncLevel>(8 - world.song->insideWorldTickMagnitude);
		arp.syncType = SYNC_TYPE_EVEN;
		LONGS_EQUAL(kStep, arp.getTicksPerPeriod());
		unpatched(params::UNPATCHED_ARP_GATE).setCurrentValueBasicForSetup(kGate);
	}
	~Freezing() {
		for (int32_t i = 0; i < 8 && getCurrentUI() != getRootUI() && getCurrentUI() != nullptr; ++i) {
			press(deluge::hid::button::BACK);
		}
		view.setActiveModControllableTimelineCounter(nullptr);
		world.song->setCurrentClip(nullptr);
		firmware_host::showNoUI();
	}
	Freezing(const Freezing&) = delete;
	Freezing& operator=(const Freezing&) = delete;
	Freezing(Freezing&&) = delete;
	Freezing& operator=(Freezing&&) = delete;

	[[nodiscard]] AutoParam& unpatched(int32_t p) const { return clip->paramManager.getUnpatchedParamSet()->params[p]; }

	// A row of the synth (or MIDI or CV clip) at the pitch, with notes, and its own length and direction if given.
	// NOLINTNEXTLINE(modernize-use-nodiscard): only some tests need the row
	NoteRow* row(int32_t y, Spans const& notes, int32_t length = 0,
	             SequenceDirection direction = SequenceDirection::OBEY_PARENT) const {
		NoteRow* row = clip->noteRows.insertNoteRowAtY(y);
		CHECK(row != nullptr);
		row->loopLengthIfIndependent = length;
		row->sequenceDirectionMode = direction;
		std::array<char, MODEL_STACK_MAX_SIZE> memory{};
		auto* stack = world.stack(memory)->addTimelineCounter(clip)->addNoteRow(y, row);
		for (auto const& [pos, note_length] : notes) {
			CHECK(row->attemptNoteAdd(pos, note_length, 100, kNumProbabilityValues, Iterance{}, 0, stack, nullptr)
			      != 0);
		}
		return row;
	}
	// A kit row, after the others, with notes, its own length and direction if given, and a new sound drum (as the
	// kit's first row has) unless without_drum.
	// NOLINTNEXTLINE(modernize-use-nodiscard): only some tests need the row
	NoteRow* kitRow(Spans const& notes, int32_t length = 0,
	                SequenceDirection direction = SequenceDirection::OBEY_PARENT, bool with_drum = true) const {
		const int32_t index = clip->noteRows.getNumElements();
		NoteRow* row = clip->noteRows.insertNoteRowAtIndex(index);
		CHECK(row != nullptr);
		std::array<char, MODEL_STACK_MAX_SIZE> memory{};
		auto* stack = world.stack(memory)->addTimelineCounter(clip)->addNoteRow(index, row);
		if (with_drum) {
			ParamManagerForTimeline drum_params;
			CHECK(drum_params.setupWithPatching() == Error::NONE);
			auto* drum = create<SoundDrum>();
			Sound::initParams(&drum_params);
			world.kit->addDrum(drum);
			drum->setupAsSample(&drum_params);
			row->setDrum(drum, world.kit, stack, nullptr, &drum_params);
		}
		row->loopLengthIfIndependent = length;
		row->sequenceDirectionMode = direction;
		addNotes(index, row, notes);
		return row;
	}
	void addNotes(int32_t id, NoteRow* row, Spans const& notes, bool fill = false) const {
		std::array<char, MODEL_STACK_MAX_SIZE> memory{};
		auto* stack = world.stack(memory)->addTimelineCounter(clip)->addNoteRow(id, row);
		for (auto const& [pos, note_length] : notes) {
			CHECK(row->attemptNoteAdd(pos, note_length, 100, kNumProbabilityValues, Iterance{},
			                          fill ? FillMode::FILL : FillMode::OFF, stack, nullptr)
			      != 0);
		}
	}

	// Automation of one of the clip's unpatched parameters: two nodes.
	void automate(int32_t p) const {
		std::array<char, MODEL_STACK_MAX_SIZE> memory{};
		ModelStackWithAutoParam* lane =
		    world.stack(memory)
		        ->addTimelineCounter(clip)
		        ->addOtherTwoThingsButNoNoteRow(clip->output->toModControllable(), &clip->paramManager)
		        ->getUnpatchedAutoParamFromId(p);
		CHECK(lane->autoParam != nullptr);
		CHECK(lane->autoParam->setNodeAtPos(0, 1 << 28, false) >= 0);
		CHECK(lane->autoParam->setNodeAtPos(kBar / 2, -(1 << 28), false) >= 0);
		clip->paramManager.getUnpatchedParamSet()->paramHasAutomationNow(
		    clip->paramManager.getUnpatchedParamSetSummary(), p);
		CHECK(clip->paramManager.mightContainAutomation());
	}
	[[nodiscard]] bool automated(int32_t p) const { return unpatched(p).isAutomated(); }

	void chord(std::vector<int32_t> const& keys = {kC, kE, kG}) const {
		for (int32_t key : keys) {
			row(key, {{0, kBar}});
		}
	}
	void direction(SequenceDirection direction) const {
		std::array<char, MODEL_STACK_MAX_SIZE> memory{};
		clip->setSequenceDirectionMode(world.stack(memory)->addTimelineCounter(clip), direction);
	}

	// The clip's notes, by pitch (a kit's by row index): all of them, or only its fill notes, or only the others.
	enum class Fill { ANY, ONLY, NONE };
	[[nodiscard]] Notes notes(Fill fill = Fill::ANY) const {
		Notes out;
		for (int32_t i = 0; i < clip->noteRows.getNumElements(); ++i) {
			NoteRow* row = clip->noteRows.getElement(i);
			const int32_t key = clip->output->type == OutputType::KIT ? i : row->y;
			for (int32_t n = 0; n < row->notes.getNumElements(); ++n) {
				Note* note = row->notes.getElement(n);
				if (fill == Fill::ANY || (note->fill == FillMode::FILL) == (fill == Fill::ONLY)) {
					out[key].emplace_back(note->pos, note->length);
				}
			}
		}
		std::erase_if(out, [](auto const& entry) { return entry.second.empty(); });
		return out;
	}

	// FREEZE selected in the clip's sound editor and confirmed: the popup it shows.
	[[nodiscard]] std::string freeze() const {
		world.song->setCurrentClip(clip);
		deluge::gui::setRootUILowLevel(&instrumentClipView);
		view.setActiveModControllableTimelineCounter(clip);
		press(deluge::hid::button::SELECT_ENC);
		CHECK(getCurrentUI() == &soundEditor);
		firmware_host::popupTextShown().clear();
		deluge::gui::arp_freeze_menu.selectButtonPress();
		if (getCurrentUI() == &deluge::gui::context_menu::getFreezeArp()) {
			press(deluge::hid::button::SELECT_ENC);
		}
		return firmware_host::popupTextShown();
	}

	// The clip plays forwards at the length, its rows following it.
	void checkLayout(int32_t length) const {
		LONGS_EQUAL(length, clip->loopLength);
		CHECK(clip->sequenceDirectionMode == SequenceDirection::FORWARD);
		for (int32_t i = 0; i < clip->noteRows.getNumElements(); ++i) {
			NoteRow* row = clip->noteRows.getElement(i);
			if (row->notes.getNumElements() != 0) {
				LONGS_EQUAL(0, row->loopLengthIfIndependent);
				CHECK(row->sequenceDirectionMode == SequenceDirection::OBEY_PARENT);
			}
		}
	}

	// E (and its octave) is arpeggiated only while it's held, and at least once in each long enough window; C, held
	// all the time, over the whole clip; one note every 16th.
	void checkHeldOnlyIn(Spans const& windows, int32_t renderLength) const {
		const Notes frozen = notes();
		const std::vector<int32_t> e_starts = starts(frozen, {kE, kE + 12});
		for (int32_t pos : e_starts) {
			CHECK(std::ranges::any_of(windows, [&](Span w) { return w.first <= pos && pos < w.second; }));
		}
		for (auto const& [start, end] : windows) {
			if (end - start >= 6 * kStep) {
				CHECK(std::ranges::any_of(e_starts, [&](int32_t pos) { return start <= pos && pos < end; }));
			}
		}
		const std::vector<int32_t> c_starts = starts(frozen, {kC, kC + 12});
		CHECK(!c_starts.empty());
		CHECK(c_starts.front() < 2 * kStep);
		CHECK(c_starts.back() >= renderLength - 4 * kStep);
		std::vector<int32_t> all_keys;
		for (auto const& [key, spans] : frozen) {
			all_keys.push_back(key);
		}
		std::vector<int32_t> expected(renderLength / kStep);
		for (size_t i = 0; i < expected.size(); ++i) {
			expected[i] = static_cast<int32_t>(i) * kStep;
		}
		CHECK((starts(frozen, all_keys) == expected));
	}
};

constexpr char const* kFrozen = "Arp frozen";
} // namespace

// The chord's notes are replaced by what the arp plays of them, the arp is switched off, and the menu is left for the
// clip, which plays forwards at its length.
TEST(ArpFreezeTests, FreezingWritesTheArpeggiatedNotes) {
	Freezing song;
	song.chord();

	STRCMP_EQUAL(kFrozen, song.freeze().c_str());

	CHECK((song.notes() == fullChord(kStep)));
	CHECK(song.clip->arpSettings.mode == ArpMode::OFF);
	song.checkLayout(kBar);
	CHECK(getCurrentUI() == &instrumentClipView);
}

TEST(ArpFreezeTests, EighthsTripletsAndDottedNotesAreFrozenAtTheirPeriod) {
	struct Rate {
		int32_t level_offset;
		SyncType type;
		int32_t period;
	};
	for (Rate rate : {Rate{.level_offset = -1, .type = SYNC_TYPE_EVEN, .period = 2 * kStep},
	                  Rate{.level_offset = 0, .type = SYNC_TYPE_TRIPLET, .period = kStep * 2 / 3},
	                  Rate{.level_offset = 0, .type = SYNC_TYPE_DOTTED, .period = kStep * 3 / 2}}) {
		Freezing song;
		song.chord();
		song.clip->arpSettings.syncLevel = static_cast<SyncLevel>(song.clip->arpSettings.syncLevel + rate.level_offset);
		song.clip->arpSettings.syncType = rate.type;

		STRCMP_EQUAL(kFrozen, song.freeze().c_str());

		CHECK((song.notes() == fullChord(rate.period)));
	}
}

// An arp which isn't synced is frozen at the song's tempo: evenly spaced, up the chord.
TEST(ArpFreezeTests, AnUnsyncedArpIsFrozenEvenlySpaced) {
	Freezing song;
	song.chord();
	song.clip->arpSettings.syncLevel = SYNC_LEVEL_NONE;

	STRCMP_EQUAL(kFrozen, song.freeze().c_str());

	std::vector<std::pair<int32_t, int32_t>> played; // position, pitch
	for (auto const& [key, spans] : song.notes()) {
		for (auto const& [pos, length] : spans) {
			played.emplace_back(pos, key);
		}
	}
	std::ranges::sort(played);
	CHECK(played.size() > 3);
	std::vector<int32_t> gaps;
	for (size_t i = 1; i < played.size(); ++i) {
		gaps.push_back(played[i].first - played[i - 1].first);
	}
	CHECK(*std::ranges::max_element(gaps) - *std::ranges::min_element(gaps) <= 1);
	const std::array<int32_t, 6> cycle{kC, kE, kG, kC + 12, kE + 12, kG + 12};
	for (size_t i = 0; i < played.size(); ++i) {
		LONGS_EQUAL(cycle[i % 6], played[i].second);
	}
}

// Notes filling the whole clip keep sounding as a ping-pong clip turns, as when playing: the pattern carries on
// rather than starting again.
TEST(ArpFreezeTests, NotesFillingAPingPongClipKeepThePatternGoingAsItTurns) {
	Freezing song;
	song.chord();
	song.direction(SequenceDirection::PINGPONG);

	STRCMP_EQUAL(kFrozen, song.freeze().c_str());

	song.checkLayout(2 * kBar);
	CHECK((song.notes() == fullChord(kStep, 2 * kBar)));
}

// C held all the time, E only part of the time: in a reversed clip E is arpeggiated where it sounds backwards.
TEST(ArpFreezeTests, AReversedClipIsWrittenOutAsItSounds) {
	Freezing song;
	const Span e_note{0, 8 * kStep};
	song.row(kC, {{0, kBar}});
	song.row(kE, {e_note});
	song.direction(SequenceDirection::REVERSE);

	STRCMP_EQUAL(kFrozen, song.freeze().c_str());

	song.checkLayout(kBar);
	song.checkHeldOnlyIn(soundingWindows(e_note, kBar, SequenceDirection::REVERSE, kBar), kBar);
}

// A ping-pong clip is written out forwards then backwards.
TEST(ArpFreezeTests, APingPongClipIsWrittenOutForwardsThenBackwards) {
	Freezing song;
	const Span e_note{0, 8 * kStep};
	song.row(kC, {{0, kBar}});
	song.row(kE, {e_note});
	song.direction(SequenceDirection::PINGPONG);

	STRCMP_EQUAL(kFrozen, song.freeze().c_str());

	song.checkLayout(2 * kBar);
	song.checkHeldOnlyIn(soundingWindows(e_note, kBar, SequenceDirection::PINGPONG, 2 * kBar), 2 * kBar);
}

// A row with its own length is written out until it lines up with the clip again.
TEST(ArpFreezeTests, ARowWithItsOwnLengthIsWrittenOutUntilItLinesUp) {
	Freezing song;
	const Span e_note{0, 6 * kStep};
	const int32_t row_length = 12 * kStep;
	song.row(kC, {{0, kBar}});
	song.row(kE, {e_note}, row_length);

	STRCMP_EQUAL(kFrozen, song.freeze().c_str());

	const int32_t render_length = std::lcm(kBar, row_length);
	song.checkLayout(render_length);
	song.checkHeldOnlyIn(soundingWindows(e_note, row_length, SequenceDirection::FORWARD, render_length), render_length);
}

TEST(ArpFreezeTests, ARowWithItsOwnDirectionIsWrittenOutAsItSounds) {
	Freezing song;
	const Span e_note{0, 6 * kStep};
	song.row(kC, {{0, kBar}});
	song.row(kE, {e_note}, 0, SequenceDirection::REVERSE);

	STRCMP_EQUAL(kFrozen, song.freeze().c_str());

	song.checkLayout(kBar);
	song.checkHeldOnlyIn(soundingWindows(e_note, kBar, SequenceDirection::REVERSE, kBar), kBar);
}

TEST(ArpFreezeTests, APingPongRowWithItsOwnLengthInAReversedClipIsWrittenOut) {
	Freezing song;
	const Span e_note{2 * kStep, 6 * kStep};
	const int32_t row_length = 12 * kStep;
	song.row(kC, {{0, kBar}});
	song.row(kE, {e_note}, row_length, SequenceDirection::PINGPONG);
	song.direction(SequenceDirection::REVERSE);

	STRCMP_EQUAL(kFrozen, song.freeze().c_str());

	const int32_t render_length = std::lcm(kBar, 2 * row_length);
	song.checkLayout(render_length);
	song.checkHeldOnlyIn(soundingWindows(e_note, row_length, SequenceDirection::PINGPONG, render_length),
	                     render_length);
}

// Undo brings back the notes, the layout and the arp; redo freezes again, the same.
TEST(ArpFreezeTests, UndoRestoresTheClipAndRedoFreezesItAgain) {
	Freezing song;
	const Span e_note{2 * kStep, 6 * kStep};
	song.row(kC, {{0, kBar}});
	song.row(kE, {e_note}, 12 * kStep, SequenceDirection::PINGPONG);
	song.direction(SequenceDirection::PINGPONG);
	const Notes before = song.notes();

	STRCMP_EQUAL(kFrozen, song.freeze().c_str());
	const Notes frozen = song.notes();
	const int32_t frozen_length = song.clip->loopLength;

	actionLogger.undo();
	CHECK((song.notes() == before));
	LONGS_EQUAL(kBar, song.clip->loopLength);
	CHECK(song.clip->sequenceDirectionMode == SequenceDirection::PINGPONG);
	NoteRow* e_row = song.clip->getNoteRowForYNote(kE);
	CHECK(e_row != nullptr);
	LONGS_EQUAL(12 * kStep, e_row->loopLengthIfIndependent);
	CHECK(e_row->sequenceDirectionMode == SequenceDirection::PINGPONG);
	CHECK(song.clip->arpSettings.mode == ArpMode::ARP);

	actionLogger.redo();
	CHECK((song.notes() == frozen));
	LONGS_EQUAL(frozen_length, song.clip->loopLength);
	CHECK(song.clip->arpSettings.mode == ArpMode::OFF);
}

namespace {
InstrumentClip* kitClip(Instruments& world) {
	world.kit_clip->affectEntire = true; // The kit's menu, where the kit arp's Freeze is
	return world.kit_clip;
}
InstrumentClip* midiClip(Instruments& world) {
	return world.addMidiClip();
}

// The clip's notes, layout and arp as they were: what a refusal leaves.
struct Before {
	Notes notes;
	int32_t length;
	SequenceDirection direction;
	ArpMode mode;
	explicit Before(Freezing& song)
	    : notes(song.notes()), length(song.clip->loopLength), direction(song.clip->sequenceDirectionMode),
	      mode(song.clip->arpSettings.mode) {}
	void check(Freezing& song) const {
		CHECK((song.notes() == notes));
		LONGS_EQUAL(length, song.clip->loopLength);
		CHECK(song.clip->sequenceDirectionMode == direction);
		CHECK(song.clip->arpSettings.mode == mode);
		// Refused before the menu was left: it's still open, behind the popup
		CHECK(getCurrentUI() == &soundEditor);
	}
};
} // namespace

// The arp's second octave of C lands on a muted row, where the note would be silent: refused, leaving everything as it
// was and the menu open.
TEST(ArpFreezeTests, AMutedRowInTheWayIsRefused) {
	Freezing song;
	song.row(kC, {{0, kBar}});
	song.row(kC + 12, {})->muted = true;
	const Before before(song);

	STRCMP_EQUAL("Can't freeze: arp plays a muted row", song.freeze().c_str());

	before.check(song);
}

// Writing out a ping-pong clip would have to write out its automation too, which isn't done: refused. A clip keeping
// its layout is frozen with its automation left as it is.
TEST(ArpFreezeTests, AutomationRefusesAFreezeWhichChangesTheLayoutAndIsKeptOtherwise) {
	{
		Freezing song;
		song.chord();
		song.direction(SequenceDirection::PINGPONG);
		song.automate(params::UNPATCHED_BASS);
		const Before before(song);

		STRCMP_EQUAL("Can't freeze: automation in the way", song.freeze().c_str());

		before.check(song);
		CHECK(song.automated(params::UNPATCHED_BASS));
	}
	Freezing song;
	song.chord();
	song.automate(params::UNPATCHED_BASS);

	STRCMP_EQUAL(kFrozen, song.freeze().c_str());

	CHECK((song.notes() == fullChord(kStep)));
	song.checkLayout(kBar);
	CHECK(song.automated(params::UNPATCHED_BASS));
}

// Automated note probability would keep randomizing the frozen notes: refused.
TEST(ArpFreezeTests, AutomatedNoteProbabilityIsRefused) {
	Freezing song;
	song.chord();
	song.automate(params::UNPATCHED_NOTE_PROBABILITY);
	const Before before(song);

	STRCMP_EQUAL("Can't freeze: automation in the way", song.freeze().c_str());

	before.check(song);
	CHECK(song.automated(params::UNPATCHED_NOTE_PROBABILITY));
}

// With the arp off, FREEZE shows that it is, and freezes nothing.
TEST(ArpFreezeTests, FreezeWithTheArpOffShowsItIsOff) {
	Freezing song;
	song.chord();
	song.clip->arpSettings.mode = ArpMode::OFF;
	const Before before(song);

	STRCMP_EQUAL("Arp is off", song.freeze().c_str());

	before.check(song);
}

// While recording, the notes could change as they're frozen: refused.
TEST(ArpFreezeTests, FreezingIsRefusedWhileRecording) {
	Freezing song;
	song.chord();
	const Before before(song);
	std::string shown;
	{
		firmware_host::Playing playing(*song.world.song);
		playbackHandler.recording = RecordingMode::NORMAL;
		shown = song.freeze();
		playbackHandler.recording = RecordingMode::OFF;
	}

	STRCMP_EQUAL("Clip is recording", shown.c_str());
	before.check(song);
}

// Rows whose lengths only line up after more than about a million ticks, or more frozen notes than a clip can hold:
// refused.
TEST(ArpFreezeTests, TooLongOrTooManyNotesIsRefused) {
	{
		Freezing song;
		song.clip->loopLength = 1021;
		song.row(kC, {{0, 1021}});
		song.row(kE, {{0, 500}}, 1031);
		const Before before(song);

		STRCMP_EQUAL("Can't freeze: row lengths only line up after too long", song.freeze().c_str());

		before.check(song);
	}
	Freezing song;
	song.clip->loopLength = 1100 * kBar; // 17,600 16ths
	for (int32_t key : {kC, kE, kG}) {
		song.row(key, {{0, 1100 * kBar}});
	}
	const Before before(song);

	STRCMP_EQUAL("Can't freeze: too many notes", song.freeze().c_str());

	before.check(song);
}

namespace {
// Unless the row sounds all the time, it's played at least once in each window where it sounds.
void checkPlayedInEachWindow(Spans const& notes, Spans const& windows) {
	if (windows.size() == 1 && windows.front().second - windows.front().first >= kBar) {
		return;
	}
	for (auto const& [start, end] : windows) {
		CHECK(std::ranges::any_of(notes, [&](Span n) { return start <= n.first && n.first < end; }));
	}
}

// Each row's frozen notes fall while its notes sound (its windows), at the gate, and once in each window of the rows
// which don't sound all the time; together they play every 16th of a bar.
void checkKitRowsPlayed(Notes const& rows, std::map<int32_t, Spans> const& windows) {
	std::vector<std::pair<int32_t, int32_t>> played; // position, row
	for (auto const& [row, row_windows] : windows) {
		auto it = rows.find(row);
		if (it == rows.end()) {
			continue;
		}
		for (auto const& [pos, length] : it->second) {
			played.emplace_back(pos, row);
			LONGS_EQUAL(gateTicks(kStep), length);
			CHECK(std::ranges::any_of(row_windows, [&](Span w) { return w.first <= pos && pos < w.second; }));
		}
		checkPlayedInEachWindow(it->second, row_windows);
	}
	std::ranges::sort(played);
	LONGS_EQUAL(16, played.size());
	for (size_t i = 0; i < played.size(); ++i) {
		LONGS_EQUAL(static_cast<int32_t>(i) * kStep, played[i].first);
	}
}
} // namespace

// The kit arp plays rows, its keys being row indexes (an octave up is 12 rows up). Its notes land on the rows it plays;
// rows with their own length or direction are written out as they sound; a row not in the kit arp, and the rows' own
// arps, are left as they are.
TEST(ArpFreezeTests, AKitsArpIsFrozenIntoItsRows) {
	Freezing song(kitClip);
	song.addNotes(0, song.world.row, {{0, kBar}});                  // Held all the time
	NoteRow* own_length = song.kitRow({{0, 4 * kStep}}, 8 * kStep); // Own length, own arp on
	song.kitRow({{0, 4 * kStep}}, 0, SequenceDirection::REVERSE);   // Plays backwards
	NoteRow* outside = song.kitRow({{2 * kStep, kStep}});           // Not in the kit arp
	auto* own_arp = static_cast<SoundDrum*>(own_length->drum);
	own_arp->arpSettings.mode = ArpMode::ARP;
	static_cast<SoundDrum*>(outside->drum)->arpSettings.includeInKitArp = false;

	STRCMP_EQUAL(kFrozen, song.freeze().c_str());

	song.checkLayout(kBar);
	const Notes rows = song.notes();
	checkKitRowsPlayed(rows, {
	                             {0, {{0, kBar}}},
	                             {1, soundingWindows({0, 4 * kStep}, 8 * kStep, SequenceDirection::FORWARD, kBar)},
	                             {2, soundingWindows({0, 4 * kStep}, kBar, SequenceDirection::REVERSE, kBar)},
	                         });
	CHECK((rows.at(3) == Spans{{2 * kStep, kStep}}));
	CHECK(song.clip->arpSettings.mode == ArpMode::OFF);
	CHECK(own_arp->arpSettings.mode == ArpMode::ARP);
	CHECK_FALSE(static_cast<SoundDrum*>(outside->drum)->arpSettings.includeInKitArp);
}

// Undo brings back the kit's notes, its rows' lengths and directions, and its kit arp.
TEST(ArpFreezeTests, UndoBringsBackAKit) {
	Freezing song(kitClip);
	song.addNotes(0, song.world.row, {{0, kBar}});
	song.kitRow({{0, 4 * kStep}}, 8 * kStep);
	song.kitRow({{0, 4 * kStep}}, 0, SequenceDirection::REVERSE);
	const Notes before = song.notes();

	STRCMP_EQUAL(kFrozen, song.freeze().c_str());
	actionLogger.undo();

	CHECK((song.notes() == before));
	LONGS_EQUAL(8 * kStep, song.clip->noteRows.getElement(1)->loopLengthIfIndependent);
	CHECK(song.clip->noteRows.getElement(2)->sequenceDirectionMode == SequenceDirection::REVERSE);
	CHECK(song.clip->arpSettings.mode == ArpMode::ARP);
}

// Row 0 held, the kit arp over 2 octaves: it plays rows 0 and 12. Row 12 not in the kit arp, or muted: refused.
TEST(ArpFreezeTests, AKitArpPlayingARowOutsideItIsRefused) {
	for (bool muted : {false, true}) {
		Freezing song(kitClip);
		song.clip->arpSettings.numOctaves = 2;
		song.addNotes(0, song.world.row, {{0, kBar}});
		for (int32_t i = 1; i < 12; ++i) {
			song.kitRow({}, 0, SequenceDirection::OBEY_PARENT, false);
		}
		NoteRow* row_12 = song.kitRow({});
		if (muted) {
			row_12->muted = true;
		}
		else {
			static_cast<SoundDrum*>(row_12->drum)->arpSettings.includeInKitArp = false;
		}
		const Before before(song);

		STRCMP_EQUAL("Can't freeze: arp plays a row outside the kit arp", song.freeze().c_str());

		before.check(song);
	}
}

// No row is in the kit arp: there's nothing to freeze, and the kit arp stays on.
TEST(ArpFreezeTests, AKitWithNothingGoingToItsArpIsRefused) {
	Freezing song(kitClip);
	song.addNotes(0, song.world.row, {{0, kBar}});
	song.world.drum->arpSettings.includeInKitArp = false;
	static_cast<SoundDrum*>(song.kitRow({{2 * kStep, kStep}})->drum)->arpSettings.includeInKitArp = false;
	const Before before(song);

	STRCMP_EQUAL("Nothing to freeze", song.freeze().c_str());

	before.check(song);
}

// An empty row with its own length and direction doesn't take part: the clip isn't written out over 5 bars (which
// the kit's automation would refuse), and the row keeps its length and direction.
TEST(ArpFreezeTests, AnEmptyKitRowIsLeftAsItIs) {
	Freezing song(kitClip);
	song.addNotes(0, song.world.row, {{0, kBar}});
	NoteRow* empty = song.kitRow({}, 5 * kStep, SequenceDirection::REVERSE);
	song.automate(params::UNPATCHED_BASS);

	STRCMP_EQUAL(kFrozen, song.freeze().c_str());

	LONGS_EQUAL(kBar, song.clip->loopLength);
	Spans expected;
	for (int32_t pos = 0; pos < kBar; pos += kStep) {
		expected.emplace_back(pos, gateTicks(kStep));
	}
	CHECK((song.notes().at(0) == expected));
	LONGS_EQUAL(5 * kStep, empty->loopLengthIfIndependent);
	CHECK(empty->sequenceDirectionMode == SequenceDirection::REVERSE);
	CHECK(song.automated(params::UNPATCHED_BASS));
}

namespace {
using Fill = Freezing::Fill;
Notes keyed(int32_t key, Spans spans) {
	return Notes{{key, std::move(spans)}};
}
Spans everyStep(int32_t length = kBar, int32_t note_length = gateTicks(kStep)) {
	Spans spans;
	for (int32_t pos = 0; pos < length; pos += kStep) {
		spans.emplace_back(pos, note_length);
	}
	return spans;
}
} // namespace

// E only plays while FILL is held, so the arp gets C and G only. The fill note is kept as it is.
TEST(ArpFreezeTests, FillNotesAreLeftOutOfTheArpAndKept) {
	Freezing song;
	song.row(kC, {{0, kBar}});
	song.addNotes(kE, song.row(kE, {}), {{0, kBar}}, true);
	song.row(kG, {{0, kBar}});

	STRCMP_EQUAL(kFrozen, song.freeze().c_str());

	CHECK((song.notes(Fill::NONE) == fullChord(kStep, kBar, {kC, kG, kC + 12, kG + 12})));
	CHECK((song.notes(Fill::ONLY) == keyed(kE, {{0, kBar}})));
}

// Fill notes on a row going to the arp (C, released on the last tick for a fill note) and on a row the arp plays (C')
// are kept as they are, beside the frozen notes.
TEST(ArpFreezeTests, FillNotesOnFrozenRowsAreKept) {
	Freezing song;
	song.addNotes(kC, song.row(kC, {{0, kBar - 1}}), {{kBar - 1, 1}}, true);
	song.row(kE, {{0, kBar}});
	song.row(kG, {{0, kBar}});
	song.addNotes(kC + 12, song.row(kC + 12, {}), {{4 * kStep, 4 * kStep}}, true);

	STRCMP_EQUAL(kFrozen, song.freeze().c_str());

	CHECK((song.notes(Fill::NONE) == fullChord(kStep)));
	CHECK((song.notes(Fill::ONLY) == Notes{{kC, {{kBar - 1, 1}}}, {kC + 12, {{4 * kStep, 4 * kStep}}}}));
	song.checkLayout(kBar);
}

// The arp plays C' on the 4th 16th, where a fill note is; or a row with its own length, written out over 3 bars, has a
// fill note which would have to be written out too: refused.
TEST(ArpFreezeTests, FillNotesInTheWayOrToBeWrittenOutAreRefused) {
	{
		Freezing song;
		song.chord();
		song.addNotes(kC + 12, song.row(kC + 12, {}), {{3 * kStep, 2 * kStep}}, true);
		const Before before(song);

		STRCMP_EQUAL("Can't freeze: fill notes in the way", song.freeze().c_str());

		before.check(song);
	}
	Freezing song;
	song.row(kC, {{0, kBar}});
	song.addNotes(kE, song.row(kE, {{0, 6 * kStep}}, 12 * kStep), {{8 * kStep, 2 * kStep}}, true);
	const Before before(song);

	STRCMP_EQUAL("Can't freeze: fill notes in the way", song.freeze().c_str());

	before.check(song);
}

// In C# major, C#9 (121) held, the arp over 2 octaves: it plays the second octave as G9 (127), the highest note, which
// is outside the scale and has no row. It's frozen as an accidental: the song's scale doesn't change, and the clip's
// empty muted row stays.
TEST(ArpFreezeTests, ANoteOutsideTheScaleBecomesAnAccidental) {
	Freezing song;
	song.world.song->key.rootNote = 1;
	song.clip->inScaleMode = true;
	const MusicalKey key = song.world.song->key;
	song.row(104, {})->muted = true;
	song.row(121, {{0, kBar}});

	STRCMP_EQUAL(kFrozen, song.freeze().c_str());

	Notes expected;
	for (int32_t i = 0; i * kStep < kBar; ++i) {
		expected[i % 2 == 0 ? 121 : 127].emplace_back(i * kStep, gateTicks(kStep));
	}
	CHECK((song.notes() == expected));
	CHECK(song.clip->getNoteRowForYNote(104) != nullptr);
	LONGS_EQUAL(key.rootNote, song.world.song->key.rootNote);
	CHECK(song.world.song->key.modeNotes == key.modeNotes);
}

// G9 (127) held, with chords on every step: the arp keeps the note it makes a chord on within 0-127, not the notes it
// adds above it. A synth plays them, a MIDI clip doesn't send them; either way rows only go up to 127, so they're left
// out.
TEST(ArpFreezeTests, ChordNotesAbove127AreLeftOut) {
	{
		Freezing song;
		song.clip->arpSettings.numOctaves = 1;
		song.unpatched(params::UNPATCHED_ARP_CHORD_PROBABILITY).setCurrentValueBasicForSetup(INT32_MAX);
		song.unpatched(params::UNPATCHED_ARP_CHORD_POLYPHONY).setCurrentValueBasicForSetup(INT32_MAX);
		song.row(127, {{0, kBar}});

		STRCMP_EQUAL(kFrozen, song.freeze().c_str());

		CHECK((song.notes() == keyed(127, everyStep())));
		LONGS_EQUAL(1, song.clip->noteRows.getNumElements());
	}
	Freezing song(midiClip);
	song.clip->arpSettings.numOctaves = 1;
	song.clip->arpSettings.chordProbability = UINT32_MAX;
	song.clip->arpSettings.chordPolyphony = UINT32_MAX;
	song.row(127, {{0, kBar}});

	STRCMP_EQUAL(kFrozen, song.freeze().c_str());

	CHECK((song.notes() == keyed(127, everyStep())));
	LONGS_EQUAL(1, song.clip->noteRows.getNumElements());
}

// A MIDI clip's and a CV clip's arps are frozen as a synth's.
TEST(ArpFreezeTests, MidiAndCvClipsAreFrozen) {
	for (auto choose : {midiClip, +[](Instruments& world) { return world.addCvClip(); }}) {
		Freezing song(choose);
		song.chord();

		STRCMP_EQUAL(kFrozen, song.freeze().c_str());

		CHECK((song.notes() == fullChord(kStep)));
		CHECK(song.clip->arpSettings.mode == ArpMode::OFF);
	}
}

// A MIDI clip's and a CV clip's note probability is a parameter: automated, it refuses the freeze, and set, it's reset
// by the freeze, so the frozen notes all play, and comes back with an undo.
TEST(ArpFreezeTests, MidiAndCvClipsNoteProbabilityIsResetAndRefusedAutomated) {
	constexpr int32_t kAlways = 2147483647;
	constexpr int32_t kSometimes = kAlways - 1000;
	for (auto choose : {midiClip, +[](Instruments& world) { return world.addCvClip(); }}) {
		{
			Freezing song(choose);
			song.chord();
			song.automate(params::UNPATCHED_NOTE_PROBABILITY);
			const Before before(song);

			STRCMP_EQUAL("Can't freeze: automation in the way", song.freeze().c_str());

			before.check(song);
			CHECK(song.automated(params::UNPATCHED_NOTE_PROBABILITY));
		}
		Freezing song(choose);
		song.chord();
		AutoParam& probability = song.unpatched(params::UNPATCHED_NOTE_PROBABILITY);
		probability.setCurrentValueBasicForSetup(kSometimes);

		STRCMP_EQUAL(kFrozen, song.freeze().c_str());
		LONGS_EQUAL(kAlways, probability.getCurrentValue());

		actionLogger.undo();
		LONGS_EQUAL(kSometimes, probability.getCurrentValue());
	}
}

// Chords of 6 notes, played again every 4 16ths: the notes of a chord start together and go to the arp from the bottom
// row up, as when playing. In "as played" mode it plays the first 4 of them in that order each time, also when frozen
// again after an undo.
TEST(ArpFreezeTests, AsPlayedChordsKeepTheOrderPlaybackGivesThem) {
	Freezing song;
	song.clip->arpSettings.noteMode = ArpNoteMode::AS_PLAYED;
	song.clip->arpSettings.numOctaves = 1;
	const std::array<int32_t, 6> keys{kC, kC + 2, kE, kE + 1, kG, kG + 2};
	Spans chords;
	for (int32_t pos = 0; pos < kBar; pos += 4 * kStep) {
		chords.emplace_back(pos, 4 * kStep);
	}
	for (int32_t key : keys) {
		song.row(key, chords);
	}
	Notes expected;
	for (int32_t i = 0; i < 4; ++i) {
		for (auto const& [pos, length] : chords) {
			expected[keys[i]].emplace_back(pos + (i * kStep), gateTicks(kStep));
		}
	}

	STRCMP_EQUAL(kFrozen, song.freeze().c_str());
	CHECK((song.notes() == expected));

	actionLogger.undo();
	STRCMP_EQUAL(kFrozen, song.freeze().c_str());
	CHECK((song.notes() == expected));
}

// The gate is checked once a tick, so a 95% gate's notes end 2 ticks before the next (22.8 ticks rounded down), and a
// full gate's notes touch. With glide, each note lasts until a tick after the next starts, the last until the clip
// ends.
TEST(ArpFreezeTests, GateAndGlideSetHowLongNotesLast) {
	for (int32_t gate : {0x73333333, 0x7FFFFFFF}) {
		Freezing song;
		song.chord();
		song.unpatched(params::UNPATCHED_ARP_GATE).setCurrentValueBasicForSetup(gate);

		STRCMP_EQUAL(kFrozen, song.freeze().c_str());

		LONGS_EQUAL(gate == 0x7FFFFFFF ? kStep : kStep - 2, gateTicks(kStep, gate));
		CHECK((song.notes() == fullChord(kStep, kBar, {kC, kE, kG, kC + 12, kE + 12, kG + 12}, gate)));
	}
	Freezing song;
	song.chord();
	song.unpatched(params::UNPATCHED_ARP_GLIDE_PROBABILITY).setCurrentValueBasicForSetup(INT32_MAX);

	STRCMP_EQUAL(kFrozen, song.freeze().c_str());

	Spans played;
	for (auto const& [key, spans] : song.notes()) {
		played.insert(played.end(), spans.begin(), spans.end());
	}
	std::ranges::sort(played);
	Spans expected = everyStep(kBar, kStep + 1);
	expected.back().second = kStep;
	CHECK((played == expected));
}

// A ping-pong clip with a row of its own length is written out over 6 bars, and the clip's instances in the
// arrangement keep their lengths, also through undo and redo: they play the start of the frozen clip, as before.
TEST(ArpFreezeTests, ArrangementInstancesKeepTheirLengths) {
	Freezing song;
	song.row(kC, {{0, kBar}});
	song.row(kE, {{0, 8 * kStep}});
	song.direction(SequenceDirection::PINGPONG);
	ClipInstanceVector& instances = song.clip->output->clipInstances;
	const std::array<Span, 2> placed{Span{0, kBar}, Span{kBar + (kBar / 2), kBar}};
	for (auto const& [pos, length] : placed) {
		ClipInstance* instance = instances.getElement(instances.insertAtKey(pos));
		CHECK(instance != nullptr);
		instance->length = length;
		instance->clip = song.clip;
	}
	auto check_instances = [&] {
		LONGS_EQUAL(2, instances.getNumElements());
		for (int32_t i = 0; i < 2; ++i) {
			LONGS_EQUAL(placed[i].first, instances.getElement(i)->pos);
			LONGS_EQUAL(placed[i].second, instances.getElement(i)->length);
		}
	};

	STRCMP_EQUAL(kFrozen, song.freeze().c_str());
	LONGS_EQUAL(2 * kBar, song.clip->loopLength);
	check_instances();

	actionLogger.undo();
	LONGS_EQUAL(kBar, song.clip->loopLength);
	check_instances();

	actionLogger.redo();
	LONGS_EQUAL(2 * kBar, song.clip->loopLength);
	check_instances();
}

namespace {
// The clip playing alone on the internal clock, as pressing play starts it, for as long as this lives.
class Playing {
public:
	explicit Playing(Freezing& song) {
		for (int32_t i = 0; i < song.world.song->sessionClips.getNumElements(); ++i) {
			Clip* clip = song.world.song->sessionClips.getClipAtIndex(i);
			clip->activeIfNoSolo = clip == song.clip;
		}
		playbackHandler.setupPlaybackUsingInternalClock();
	}
	~Playing() { playbackHandler.endPlayback(); }
	Playing(const Playing&) = delete;
	Playing& operator=(const Playing&) = delete;
	Playing(Playing&&) = delete;
	Playing& operator=(Playing&&) = delete;

	// Plays on for some ticks, as the audio engine does: each of the clock's ticks actioned as it falls due.
	static void play(int32_t ticks) {
		const uint32_t end = AudioEngine::audioSampleTimer + (static_cast<uint32_t>(ticks) * 2205);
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
};
} // namespace

// Frozen while playing, with the clip armed to stop: it stays armed, also through undo and redo, and its notes are
// frozen as when stopped.
TEST(ArpFreezeTests, AClipArmedToStopStaysArmed) {
	Freezing song;
	const int32_t length = 4 * kBar;
	song.clip->loopLength = length;
	for (int32_t key : {kC, kE, kG}) {
		song.row(key, {{0, length}});
	}
	Playing playing(song);
	Playing::play(5 * kStep);
	song.clip->armState = ArmState::ON_NORMAL;

	STRCMP_EQUAL(kFrozen, song.freeze().c_str());
	CHECK(song.clip->armState == ArmState::ON_NORMAL);
	CHECK((song.notes() == fullChord(kStep, length)));

	actionLogger.undo();
	CHECK(song.clip->armState == ArmState::ON_NORMAL);
	actionLogger.redo();
	CHECK(song.clip->armState == ArmState::ON_NORMAL);
	song.clip->armState = ArmState::OFF;
}

// C and E held, the arp over 2 octaves: C' and E' get new rows, below 4 muted rows (which don't go to the arp). Each
// new row is made in the lower half of the rows, which moves the rows below it in memory. Undo brings back the clip as
// it was, without frozen notes left on any of the new rows.
TEST(ArpFreezeTests, UndoAfterNewRowsMovedOthersLeavesNoFrozenNotes) {
	Freezing song;
	song.row(kC, {{0, kBar}});
	song.row(kE, {{0, kBar}});
	for (int32_t key : {kG + 12, kG + 14, kG + 16, kC + 24}) {
		song.row(key, {{0, kStep}})->muted = true;
	}
	const Notes before = song.notes();

	STRCMP_EQUAL(kFrozen, song.freeze().c_str());
	std::vector<int32_t> keys;
	for (auto const& [key, spans] : song.notes()) {
		keys.push_back(key);
	}
	CHECK((keys == std::vector<int32_t>{kC, kE, kC + 12, kE + 12, kG + 12, kG + 14, kG + 16, kC + 24}));

	actionLogger.undo();
	CHECK((song.notes() == before));
	CHECK(song.clip->arpSettings.mode == ArpMode::ARP);
}

namespace {
// Arpeggiator::calculateSpreadVelocity()
int32_t spreadVelocity(int32_t velocity, int32_t spread) {
	if (spread == 0) {
		return velocity;
	}
	int32_t diff = 0;
	if (spread < 0) {
		diff = -static_cast<int32_t>(((static_cast<int64_t>(-spread) << 24) * (velocity - 1)) >> 32 << 1);
	}
	else {
		diff = static_cast<int32_t>(((static_cast<int64_t>(spread) << 24) * (127 - velocity)) >> 32 << 1);
	}
	return std::clamp(velocity + diff, 1, 127);
}
} // namespace

// With the randomizer locked, the velocity spread follows its saved sequence of 16 values, which starts again where
// the clip does, also where a ping-pong clip turns; the notes carry on across the turn. When the clip starts, its notes
// start before the arp is ticked (as in Session::doTickForward()): unsynced, the arp plays the first note right away,
// then starts the sequence again at the tick, so the first value is used twice. Frozen, the spread is reset so the
// notes aren't randomized again.
TEST(ArpFreezeTests, AnUnsyncedLockedRandomizerStartsAgainEachPass) {
	const std::array<int8_t, 16> spreads{0, 64, -64, 127, -127, 32, -32, 16, -16, 96, -96, 48, -48, 80, -80, 8};
	Freezing song;
	song.chord();
	song.direction(SequenceDirection::PINGPONG);
	ArpeggiatorSettings& arp = song.clip->arpSettings;
	arp.syncLevel = SYNC_LEVEL_NONE;
	arp.randomizerLock = true;
	std::ranges::copy(spreads, arp.lockedSpreadVelocityValues.begin());
	// As the parameter is, so that the saved values apply
	arp.lastLockedSpreadVelocityParameterValue = 0x80000000U;
	song.unpatched(params::UNPATCHED_SPREAD_VELOCITY).setCurrentValueBasicForSetup(0);

	STRCMP_EQUAL(kFrozen, song.freeze().c_str());

	song.checkLayout(2 * kBar);
	struct Played {
		int32_t pos;
		int32_t velocity;
		int32_t key;
	};
	std::vector<Played> played;
	for (int32_t i = 0; i < song.clip->noteRows.getNumElements(); ++i) {
		NoteRow* row = song.clip->noteRows.getElement(i);
		for (int32_t n = 0; n < row->notes.getNumElements(); ++n) {
			Note* note = row->notes.getElement(n);
			played.push_back({note->pos, note->velocity, row->y});
		}
	}
	std::ranges::sort(played, {}, &Played::pos);
	std::array<std::vector<int32_t>, 2> passes;
	for (Played const& note : played) {
		passes.at(note.pos < kBar ? 0 : 1).push_back(note.velocity);
	}
	// Without starting again, the second pass would carry on from where the first one got to
	CHECK((passes[0].size() - 1) % 16 != 0);
	std::vector<int32_t> sequence;
	sequence.reserve(played.size() + 1);
	for (size_t i = 0; i < played.size() + 1; ++i) {
		sequence.push_back(spreadVelocity(100, spreads.at(i % 16)));
	}
	std::vector<int32_t> first{sequence[0]};
	first.insert(first.end(), sequence.begin(), sequence.end());
	first.resize(passes[0].size());
	CHECK((passes[0] == first));
	CHECK((passes[1] == std::vector<int32_t>(sequence.begin(), sequence.begin() + passes[1].size())));
	const std::array<int32_t, 6> cycle{kC, kE, kG, kC + 12, kE + 12, kG + 12};
	for (size_t i = 0; i < played.size(); ++i) {
		LONGS_EQUAL(cycle[i % 6], played[i].key);
	}
	LONGS_EQUAL(INT32_MIN, song.unpatched(params::UNPATCHED_SPREAD_VELOCITY).getCurrentValue());
}
