/// @file
/// @brief The instrument clip scene's held-note editors as behaviour: what the encoders do to the notes whose pads are
///        held (velocity, nudge, probability, a semitone), what a long press, a tap and a pad pressed with another
///        hold do to the clip, and that every edit is an undo step whose undo and redo restore the clip.
///
/// A gesture is fed as the board feeds it and the notes are read back as (row, position, length, velocity). The
/// expected values come from `origin/main:src/deluge/gui/views/instrument_clip_view.cpp` (named where one is used):
/// `adjustVelocity` changes a velocity only once its popup is up, so a turn's first detent shows the value;
/// `nudgeNotes` moves a held note one tick a detent round the loop and refuses a move onto another note;
/// `nudgeHeldNotesBySemitone` moves a held note's pitch a semitone; `handleProbabilityOrIteranceEditing` takes a left
/// turn for the probability and a right turn for the iterance; or from the grid's rules.

#include "definitions_cxx.hpp"
#include "model/action/action_logger.h"
#include "model/clip/instrument_clip.h"
#include "model/note/note.h"
#include "model/note/note_row.h"
#include "model/song/song.h"
#include "project/note_probability.h"
#include "support/instrument_clip_behaviour.h"

#include "support/instrument_clip_rig.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <vector>

#include "cppspec.hpp"
#include "support/matchers/value_matchers.h"
#include "support/spec_main.h"
import deluge.ui.widgets.core.input;
import deluge.ui.shell.profile;

namespace ib = deluge::ui::test::ic_behaviour;
namespace ic = deluge::ui::test::instrument_clip;
namespace cn = deluge::ui::test::clip_note;
using deluge::ui::shell::ButtonId;
using deluge::ui::widgets::core::EncoderRole;
using ib::kAuditionColumn;
using ib::Run;

namespace {

constexpr ic::NoteKey kNone{-1, -1, -1, -1};

/// @brief The first note @p after has that @p before did not, or `kNone`.
ic::NoteKey added(const std::vector<ic::NoteKey>& before, const std::vector<ic::NoteKey>& after) {
	std::vector<ic::NoteKey> out;
	std::ranges::set_difference(after, before, std::back_inserter(out));
	return out.empty() ? kNone : out.front();
}

/// @brief The tick position of pad column @p x at the song's scroll and zoom.
int32_t pos_of(int32_t x) {
	return currentSong->persistentView.xScroll[NAVIGATION_CLIP] + x * Run::zoom();
}

/// @brief The note of the clip on row @p row at @p pos, or null.
Note* find_note(int32_t row, int32_t pos) {
	for (NoteRow& r : Run::clip().noteRows) {
		if (r.y() != row) {
			continue;
		}
		for (Note& note : r.write_notes()) {
			if (note.pos == pos) {
				return &note;
			}
		}
	}
	return nullptr;
}

/// @brief The probability of the note on @p row at @p pos in steps of five percent, the latch flag left out; -1 for no
///        note.
int32_t probability_at(int32_t row, int32_t pos) {
	Note* const note = find_note(row, pos);
	return note != nullptr ? note->probability & 127 : -1;
}

/// @brief The packed iterance of the note on @p row at @p pos; -1 for no note.
int32_t iterance_at(int32_t row, int32_t pos) {
	Note* const note = find_note(row, pos);
	return note != nullptr ? static_cast<int32_t>(note->iterance.packed()) : -1;
}

/// @brief @p notes with the note at @p from replaced by @p to.
std::vector<ic::NoteKey> replaced(std::vector<ic::NoteKey> notes, const ic::NoteKey& from, const ic::NoteKey& to) {
	const auto at = std::ranges::find(notes, from);
	if (at != notes.end()) {
		*at = to;
	}
	std::ranges::sort(notes);
	return notes;
}

/// @brief The note of the clip on row @p row at @p pos, or `kNone`.
ic::NoteKey note_at(int32_t row, int32_t pos) {
	for (const ic::NoteKey& n : Run::notes()) {
		if (std::get<0>(n) == row && std::get<1>(n) == pos) {
			return n;
		}
	}
	return kNone;
}

/// @brief The pitch of the pad row @p y.
int32_t pitch_on(uint8_t y) {
	return Run::clip().getYNoteFromYDisplay(y, currentSong);
}

} // namespace

// NOLINTBEGIN(readability-function-cognitive-complexity)
// clang-format off
describe instrument_clip_editors_behaviour_spec_body("scenes/instrument_clip editors behaviour", $ {
	// ---- velocity ---------------------------------------------------------------------------------------------

	it("shows a held note's velocity on a turn's first detent and changes it by the detents after, clamped to 1 and 127", _ {
		Run r{ic::SongKind::SYNTH};
		const int32_t row = pitch_on(r.rows.r0);
		const int32_t pos = pos_of(4);
		r.play(cn::Steps{}.down(4, r.rows.r0).wait(120));
		const ic::NoteKey before = note_at(row, pos);
		expect(before).not_().to_equal(kNone);
		r.play(cn::Steps{}.turn(EncoderRole::Horizontal, 1));
		// The detent that shows the value changes nothing.
		expect(note_at(row, pos)).to_equal(before);
		r.play(cn::Steps{}.turn(EncoderRole::Horizontal, 3));
		expect(std::get<3>(note_at(row, pos))).to_equal(std::get<3>(before) + 3);
		r.play(cn::Steps{}.turn(EncoderRole::Horizontal, -2));
		expect(std::get<3>(note_at(row, pos))).to_equal(std::get<3>(before) + 1);
		for (int i = 0; i < 40; ++i) {
			r.play(cn::Steps{}.turn(EncoderRole::Horizontal, 5));
		}
		expect(std::get<3>(note_at(row, pos))).to_equal(127);
		for (int i = 0; i < 40; ++i) {
			r.play(cn::Steps{}.turn(EncoderRole::Horizontal, -5));
		}
		expect(std::get<3>(note_at(row, pos))).to_equal(1);
		r.play(cn::Steps{}.up(4, r.rows.r0));
	});

	it("gives the next note written the velocity a held note was turned to, and keeps the turned note", _ {
		Run r{ic::SongKind::SYNTH};
		const int32_t row = pitch_on(r.rows.r0);
		r.play(cn::Steps{}.down(4, r.rows.r0).wait(120).turn(EncoderRole::Horizontal, 1)
		           .turn(EncoderRole::Horizontal, 7).up(4, r.rows.r0));
		const int32_t turned = std::get<3>(note_at(row, pos_of(4)));
		expect(turned).to_be_greater_than(0);
		const std::vector<ic::NoteKey> start = Run::notes();
		r.play(cn::Steps{}.pad(6, r.rows.r0));
		expect(std::get<3>(added(start, Run::notes()))).to_equal(turned);
		expect(note_at(row, pos_of(4))).not_().to_equal(kNone);
	});

	it("changes the velocity of every held note by the same detents, each clamped on its own", _ {
		Run r{ic::SongKind::SYNTH};
		const int32_t row0 = pitch_on(r.rows.r0);
		const int32_t row1 = pitch_on(r.rows.r1);
		const ic::NoteKey a = note_at(row0, pos_of(2));
		const ic::NoteKey b = note_at(row1, pos_of(5));
		expect(a).not_().to_equal(kNone);
		expect(b).not_().to_equal(kNone);
		r.play(cn::Steps{}.down(2, r.rows.r0).down(5, r.rows.r1).wait(120).turn(EncoderRole::Horizontal, 1)
		           .turn(EncoderRole::Horizontal, 4).up(2, r.rows.r0).up(5, r.rows.r1));
		expect(std::get<3>(note_at(row0, pos_of(2)))).to_equal(std::get<3>(a) + 4);
		expect(std::get<3>(note_at(row1, pos_of(5)))).to_equal(std::get<3>(b) + 4);
	});

	// ---- nudge -----------------------------------------------------------------------------------------------------

	it("nudges a held note a tick a detent with X held, keeps it on release, and undo and redo restore the notes", _ {
		Run r{ic::SongKind::SYNTH};
		const int32_t row = pitch_on(r.rows.r1);
		const int32_t pos = pos_of(5);
		const ic::NoteKey note = note_at(row, pos);
		expect(note).not_().to_equal(kNone);
		const std::vector<ic::NoteKey> start = Run::notes();
		actionLogger.deleteAllLogs();
		r.play(cn::Steps{}.down(5, r.rows.r1).wait(120).turn_holding(ButtonId::XEnc, EncoderRole::Horizontal, 1));
		r.play(cn::Steps{}.turn_holding(ButtonId::XEnc, EncoderRole::Horizontal, 1));
		r.play(cn::Steps{}.turn_holding(ButtonId::XEnc, EncoderRole::Horizontal, -1));
		r.play(cn::Steps{}.turn_holding(ButtonId::XEnc, EncoderRole::Horizontal, 1).up(5, r.rows.r1));
		const ic::NoteKey moved{std::get<0>(note), pos + 2, std::get<2>(note), std::get<3>(note)};
		// The nudged note is not deleted by the release of the press that moved it.
		expect(Run::notes()).to_equal(replaced(start, note, moved));
		const ib::UndoRedo walk = ib::undo_all_then_redo_all();
		expect(walk.after_undo).to_equal(start);
		expect(walk.after_redo).to_equal(replaced(start, note, moved));
	});

	it("wraps a nudge from the loop's first tick to its last, and back", _ {
		Run r{ic::SongKind::SYNTH};
		const int32_t length = Run::clip().loopLength();
		const int32_t row = pitch_on(r.rows.empty);
		r.play(cn::Steps{}.down(0, r.rows.empty).wait(120));
		expect(note_at(row, 0)).not_().to_equal(kNone);
		r.play(cn::Steps{}.turn_holding(ButtonId::XEnc, EncoderRole::Horizontal, -1));
		expect(note_at(row, 0)).to_equal(kNone);
		expect(note_at(row, length - 1)).not_().to_equal(kNone);
		r.play(cn::Steps{}.turn_holding(ButtonId::XEnc, EncoderRole::Horizontal, 1));
		expect(note_at(row, 0)).not_().to_equal(kNone);
		expect(note_at(row, length - 1)).to_equal(kNone);
		r.play(cn::Steps{}.up(0, r.rows.empty));
	});

	it("stops a nudge on the tick before the next note of the row and leaves that note as it was", _ {
		Run r{ic::SongKind::SYNTH};
		const int32_t row = pitch_on(r.rows.r0);
		const ic::NoteKey first = note_at(row, pos_of(2));
		const ic::NoteKey second = note_at(row, pos_of(3));
		expect(first).not_().to_equal(kNone);
		expect(second).not_().to_equal(kNone);
		const int32_t gap = std::get<1>(second) - std::get<1>(first);
		r.play(cn::Steps{}.down(2, r.rows.r0).wait(120));
		for (int i = 0; i < gap + 3; ++i) {
			r.play(cn::Steps{}.turn_holding(ButtonId::XEnc, EncoderRole::Horizontal, 1));
		}
		expect(note_at(row, std::get<1>(second) - 1)).not_().to_equal(kNone);
		expect(note_at(row, std::get<1>(second))).to_equal(second);
		r.play(cn::Steps{}.up(2, r.rows.r0));
	});

	// ---- probability and iterance ---------------------------------------------------------------------------

	it("takes a left select turn on a held note as its probability: the first detent shows it, each after lowers it a step, a right turn raises it", _ {
		Run r{ic::SongKind::SYNTH};
		const int32_t row = pitch_on(r.rows.r0);
		const int32_t pos = pos_of(4);
		r.play(cn::Steps{}.down(4, r.rows.r0).wait(120));
		const int32_t full = probability_at(row, pos);
		expect(full).to_equal(deluge::project::kProbabilityValueCount);
		r.play(cn::Steps{}.turn(EncoderRole::Select, -1));
		expect(probability_at(row, pos)).to_equal(full);
		r.play(cn::Steps{}.turn(EncoderRole::Select, -1));
		expect(probability_at(row, pos)).to_equal(full - 1);
		r.play(cn::Steps{}.turn(EncoderRole::Select, -1));
		expect(probability_at(row, pos)).to_equal(full - 2);
		r.play(cn::Steps{}.turn(EncoderRole::Select, 1));
		expect(probability_at(row, pos)).to_equal(full - 1);
		for (int i = 0; i < 4; ++i) {
			r.play(cn::Steps{}.turn(EncoderRole::Select, 1));
		}
		expect(probability_at(row, pos)).to_equal(full);
		r.play(cn::Steps{}.up(4, r.rows.r0));
	});

	it("takes a right select turn on a held note as its iterance, the probability staying", _ {
		Run r{ic::SongKind::SYNTH};
		const int32_t row = pitch_on(r.rows.r0);
		const int32_t pos = pos_of(4);
		r.play(cn::Steps{}.down(4, r.rows.r0).wait(120));
		const int32_t iterance = iterance_at(row, pos);
		const int32_t probability = probability_at(row, pos);
		r.play(cn::Steps{}.turn(EncoderRole::Select, 1));
		expect(iterance_at(row, pos)).to_equal(iterance);
		r.play(cn::Steps{}.turn(EncoderRole::Select, 1));
		expect(iterance_at(row, pos)).not_().to_equal(iterance);
		expect(probability_at(row, pos)).to_equal(probability);
		r.play(cn::Steps{}.up(4, r.rows.r0));
	});

	it("files a probability change as an undo step that undo and redo restore", _ {
		Run r{ic::SongKind::SYNTH};
		const int32_t row = pitch_on(r.rows.r0);
		const int32_t pos = pos_of(2);
		const std::vector<ic::NoteKey> start = Run::notes();
		const int32_t full = probability_at(row, pos);
		actionLogger.deleteAllLogs();
		r.play(cn::Steps{}.down(2, r.rows.r0).wait(120).turn(EncoderRole::Select, -1)
		           .turn(EncoderRole::Select, -1).turn(EncoderRole::Select, -1).up(2, r.rows.r0));
		expect(probability_at(row, pos)).to_equal(full - 2);
		const int32_t depth = Run::undo_depth();
		expect(depth).to_be_greater_than(0);
		for (int32_t i = 0; i < depth; ++i) {
			actionLogger.undo();
		}
		expect(probability_at(row, pos)).to_equal(full);
		expect(Run::notes()).to_equal(start);
		for (int32_t i = 0; i < depth; ++i) {
			actionLogger.redo();
		}
		expect(probability_at(row, pos)).to_equal(full - 2);
	});

	// ---- a semitone ------------------------------------------------------------------------------------------

	it("moves a held note a semitone for a vertical turn with SHIFT in scale mode, keeping its place in time, and undo restores it", _ {
		Run r{ic::SongKind::SYNTH};
		expect(Run::clip().in_scale_mode()).to_be_true();
		const int32_t row = pitch_on(r.rows.r0);
		const ic::NoteKey note = note_at(row, pos_of(2));
		expect(note).not_().to_equal(kNone);
		const std::vector<ic::NoteKey> start = Run::notes();
		actionLogger.deleteAllLogs();
		r.play(cn::Steps{}.down(2, r.rows.r0).wait(120).turn_holding(ButtonId::Shift, EncoderRole::Vertical, 1)
		           .up(2, r.rows.r0));
		const ic::NoteKey up{row + 1, std::get<1>(note), std::get<2>(note), std::get<3>(note)};
		expect(Run::notes()).to_equal(replaced(start, note, up));
		const ib::UndoRedo walk = ib::undo_all_then_redo_all();
		expect(walk.after_undo).to_equal(start);
		expect(walk.after_redo).to_equal(replaced(start, note, up));
	});

	it("moves a held note down a semitone for the opposite turn", _ {
		Run r{ic::SongKind::SYNTH};
		const int32_t row = pitch_on(r.rows.r0);
		const ic::NoteKey note = note_at(row, pos_of(2));
		const std::vector<ic::NoteKey> start = Run::notes();
		r.play(cn::Steps{}.down(2, r.rows.r0).wait(120).turn_holding(ButtonId::Shift, EncoderRole::Vertical, -1)
		           .up(2, r.rows.r0));
		const ic::NoteKey down{row - 1, std::get<1>(note), std::get<2>(note), std::get<3>(note)};
		expect(Run::notes()).to_equal(replaced(start, note, down));
	});

	// ---- the edit pads ----------------------------------------------------------------------------------------

	it("lengthens a held existing note through the pad pressed to its right, keeping the note's start and velocity", _ {
		Run r{ic::SongKind::SYNTH};
		const int32_t row = pitch_on(r.rows.r1);
		const ic::NoteKey note = note_at(row, pos_of(5));
		expect(note).not_().to_equal(kNone);
		const std::vector<ic::NoteKey> start = Run::notes();
		actionLogger.deleteAllLogs();
		r.play(cn::Steps{}.down(5, r.rows.r1).wait(120).pad(8, r.rows.r1).up(5, r.rows.r1));
		const ic::NoteKey longer{std::get<0>(note), std::get<1>(note), 4 * Run::zoom(), std::get<3>(note)};
		expect(Run::notes()).to_equal(replaced(start, note, longer));
		const ib::UndoRedo walk = ib::undo_all_then_redo_all();
		expect(walk.after_undo).to_equal(start);
		expect(walk.after_redo).to_equal(replaced(start, note, longer));
	});

	it("lengthens the note before an empty square through that square for a tap with X held", _ {
		Run r{ic::SongKind::SYNTH};
		const int32_t row = pitch_on(r.rows.r1);
		const ic::NoteKey note = note_at(row, pos_of(5));
		expect(note).not_().to_equal(kNone);
		const std::vector<ic::NoteKey> start = Run::notes();
		r.play(cn::Steps{}.hold(ButtonId::XEnc).pad(6, r.rows.r1).release(ButtonId::XEnc));
		const ic::NoteKey longer{std::get<0>(note), std::get<1>(note), 2 * Run::zoom(), std::get<3>(note)};
		expect(Run::notes()).to_equal(replaced(start, note, longer));
	});

	it("deletes a note for a tap and keeps it for a press held past the tap time", _ {
		Run r{ic::SongKind::SYNTH};
		const int32_t row = pitch_on(r.rows.r1);
		const std::vector<ic::NoteKey> start = Run::notes();
		r.play(cn::Steps{}.down(5, r.rows.r1).wait(700).up(5, r.rows.r1));
		expect(Run::notes()).to_equal(start);
		r.play(cn::Steps{}.pad(5, r.rows.r1));
		expect(note_at(row, pos_of(5))).to_equal(kNone);
	});

	it("writes nothing for an edit pad pressed while an audition is held", _ {
		Run r{ic::SongKind::SYNTH};
		const std::vector<ic::NoteKey> start = Run::notes();
		r.play(cn::Steps{}.down(kAuditionColumn, r.rows.r2).pad(9, r.rows.r0).pad(9, r.rows.r1)
		           .up(kAuditionColumn, r.rows.r2));
		expect(Run::notes()).to_equal(start);
		expect(Run::undo_depth()).to_equal(0);
	});
});
// NOLINTEND(readability-function-cognitive-complexity)
// clang-format on

DELUGE_SPEC(instrument_clip_editors_behaviour_spec, instrument_clip_editors_behaviour_spec_body)
