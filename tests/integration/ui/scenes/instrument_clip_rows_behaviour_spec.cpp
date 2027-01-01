/// @file
/// @brief The instrument clip scene's kit rows and scale mode as behaviour: what the drag, the drum creator, the drum
///        replacement and the row delete do to the kit's rows, and what SCALE does to the clip's mode and the song's
///        key, every change undone and redone to the same clip.
///
/// A gesture is fed as the board feeds it and the clip is read back: the kit's rows in order by drum, their notes, the
/// song's key and the clip's scale mode. Expected values come from `origin/main:src/deluge/gui/views/
/// instrument_clip_view.cpp` (`scrollVertical_dragSelectedNoteRow` swaps the held row with its neighbour,
/// `handleScaleButtonAction` toggles scale mode on a short press and takes the audition's row as the root), from the
/// rows the rig's kit holds, or from the symmetry of an edit and its undo.

#include "definitions_cxx.hpp"
#include "model/action/action_logger.h"
#include "model/clip/instrument_clip.h"
#include "model/drum/drum.h"
#include "model/note/note_row.h"
#include "model/song/song.h"
#include "ports/shell_guest_note_session.h"
#include "support/instrument_clip_behaviour.h"

#include "support/instrument_clip_rig.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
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
using ib::kMuteColumn;
using ib::Run;

namespace {

/// @brief The drum ids of @p order with the entry at @p from moved to @p to, the others keeping their order.
std::vector<int64_t> moved(std::vector<int64_t> order, size_t from, size_t to) {
	const int64_t drum = order[from];
	order.erase(order.begin() + static_cast<std::ptrdiff_t>(from));
	order.insert(order.begin() + static_cast<std::ptrdiff_t>(to), drum);
	return order;
}

/// @brief How far @p root is from the pitch class of @p pitch, in semitones, as 0 when they are the same note in any
///        octave.
int32_t same_pitch_class(int32_t root, int32_t pitch) {
	return ((root - pitch) % 12 + 12) % 12;
}

/// @brief The drum the pad row @p y shows, or -1 for none.
int64_t drum_on_pad(uint8_t y) {
	NoteRow* const row = Run::row_on_pad(y);
	return row != nullptr && row->drum != nullptr && row->drum->id() ? static_cast<int64_t>(*row->drum->id()) : -1;
}

} // namespace

// NOLINTBEGIN(readability-function-cognitive-complexity)
// clang-format off
describe instrument_clip_rows_behaviour_spec_body("scenes/instrument_clip rows behaviour", $ {
	// ---- the kit row drag --------------------------------------------------------------------------------------

	it("drags the auditioned kit row up a place for each detent while its mute pad is held, the others keeping their order and the row staying under its pad", _ {
		Run r{ic::SongKind::KIT};
		const std::vector<int64_t> start = Run::drum_order();
		const std::vector<ic::NoteKey> notes = Run::notes();
		expect(start.size()).to_equal(size_t{3});
		const int64_t dragged = start[0];
		actionLogger.deleteAllLogs();
		r.play(cn::Steps{}.down(kAuditionColumn, r.rows.r0).down(kMuteColumn, r.rows.r0)
		           .turn(EncoderRole::Vertical, 1));
		expect(Run::drum_order()).to_equal(moved(start, 0, 1));
		expect(drum_on_pad(r.rows.r0)).to_equal(dragged);
		r.play(cn::Steps{}.turn(EncoderRole::Vertical, 1));
		expect(Run::drum_order()).to_equal(moved(start, 0, 2));
		expect(drum_on_pad(r.rows.r0)).to_equal(dragged);
		r.play(cn::Steps{}.up(kMuteColumn, r.rows.r0).up(kAuditionColumn, r.rows.r0));
		// A row's notes go with it: the notes by drum are what they were.
		expect(Run::notes()).to_equal(notes);
	});

	it("stops the dragged row at the last and the first row of the kit, a turn past either end changing nothing", _ {
		Run r{ic::SongKind::KIT};
		const std::vector<int64_t> start = Run::drum_order();
		actionLogger.deleteAllLogs();
		// The first row cannot go down.
		r.play(cn::Steps{}.down(kAuditionColumn, r.rows.r0).down(kMuteColumn, r.rows.r0)
		           .turn(EncoderRole::Vertical, -1).up(kMuteColumn, r.rows.r0).up(kAuditionColumn, r.rows.r0));
		expect(Run::drum_order()).to_equal(start);
		expect(Run::undo_depth()).to_equal(0);
		// Dragged to the top, a further turn leaves it there.
		r.play(cn::Steps{}.down(kAuditionColumn, r.rows.r0).down(kMuteColumn, r.rows.r0)
		           .turn(EncoderRole::Vertical, 1).turn(EncoderRole::Vertical, 1).turn(EncoderRole::Vertical, 1)
		           .up(kMuteColumn, r.rows.r0).up(kAuditionColumn, r.rows.r0));
		expect(Run::drum_order()).to_equal(moved(start, 0, 2));
		expect(Run::undo_depth()).to_equal(2);
	});

	it("files each place a row is dragged as an undo step, undo putting the rows back in their order and redo returning them", _ {
		Run r{ic::SongKind::KIT};
		const std::vector<int64_t> start = Run::drum_order();
		actionLogger.deleteAllLogs();
		r.play(cn::Steps{}.down(kAuditionColumn, r.rows.r1).down(kMuteColumn, r.rows.r1)
		           .turn(EncoderRole::Vertical, 1).up(kMuteColumn, r.rows.r1).up(kAuditionColumn, r.rows.r1));
		const std::vector<int64_t> dragged = Run::drum_order();
		expect(dragged).to_equal(moved(start, 1, 2));
		expect(Run::undo_depth()).to_equal(1);
		const ib::UndoRedo walk = ib::undo_all_then_redo_all();
		expect(walk.drums_after_undo).to_equal(start);
		expect(walk.drums_after_redo).to_equal(dragged);
	});

	it("leaves the drag when the mute pad is let go: a turn after it scrolls the rows instead of moving one", _ {
		Run r{ic::SongKind::KIT};
		const std::vector<int64_t> start = Run::drum_order();
		const int32_t scroll = Run::clip().yScroll;
		r.play(cn::Steps{}.down(kAuditionColumn, r.rows.r0).down(kMuteColumn, r.rows.r0).up(kMuteColumn, r.rows.r0));
		r.play(cn::Steps{}.turn(EncoderRole::Vertical, 1).up(kAuditionColumn, r.rows.r0));
		expect(Run::drum_order()).to_equal(start);
		expect(static_cast<int32_t>(Run::clip().yScroll)).to_equal(scroll + 1);
	});

	it("does not drag with a second row auditioned: the mute pad mutes the row and a turn moves no row", _ {
		Run r{ic::SongKind::KIT};
		const std::vector<int64_t> start = Run::drum_order();
		NoteRow* const first = Run::row_on_pad(r.rows.r0);
		expect(first->muted()).to_be_false();
		r.play(cn::Steps{}.down(kAuditionColumn, r.rows.r1).down(kAuditionColumn, r.rows.r0)
		           .down(kMuteColumn, r.rows.r0).up(kMuteColumn, r.rows.r0).turn(EncoderRole::Vertical, 1)
		           .up(kAuditionColumn, r.rows.r0).up(kAuditionColumn, r.rows.r1));
		expect(Run::drum_order()).to_equal(start);
		expect(first->muted()).to_be_true();
	});

	// ---- the drum creator -----------------------------------------------------------------------------------------

	it("makes a row on a new drum of the type pressed for an audition on a pad row past the kit's rows, and every other row stays", _ {
		Run r{ic::SongKind::KIT};
		const std::vector<int64_t> start = Run::drum_order();
		actionLogger.deleteAllLogs();
		r.play(cn::Steps{}.down(kAuditionColumn, r.rows.empty).tap(ButtonId::Midi).up(kAuditionColumn, r.rows.empty));
		const std::vector<int64_t> now = Run::drum_order();
		expect(now.size()).to_equal(start.size() + 1);
		for (size_t i = 0; i < start.size(); ++i) {
			expect(now[i]).to_equal(start[i]);
		}
		NoteRow& made = Run::clip().noteRows[start.size()];
		expect(made.drum).not_().to_be_null();
		if (made.drum != nullptr) {
			expect(static_cast<int32_t>(made.drum->type)).to_equal(static_cast<int32_t>(DrumType::MIDI));
		}
		expect(made.notes().size()).to_equal(size_t{0});
	});

	it("makes a gate drum for CV and a different drum for each type, the kit growing by one row for each", _ {
		Run r{ic::SongKind::KIT};
		const size_t start = Run::drum_order().size();
		r.play(cn::Steps{}.down(kAuditionColumn, r.rows.empty).tap(ButtonId::Cv).up(kAuditionColumn, r.rows.empty));
		expect(Run::drum_order().size()).to_equal(start + 1);
		NoteRow& made = Run::clip().noteRows[start];
		expect(made.drum).not_().to_be_null();
		if (made.drum != nullptr) {
			expect(static_cast<int32_t>(made.drum->type)).to_equal(static_cast<int32_t>(DrumType::GATE));
		}
	});

	it("closes the creator on BACK without making a row, an edit pad then writing a note while the creator's pad is still held", _ {
		Run r{ic::SongKind::KIT};
		const std::vector<int64_t> start = Run::drum_order();
		const std::vector<ic::NoteKey> notes = Run::notes();
		r.play(cn::Steps{}.down(kAuditionColumn, r.rows.empty).tap(ButtonId::Back));
		r.play(cn::Steps{}.pad(0, r.rows.r0));
		expect(Run::notes().size()).to_equal(notes.size() + 1);
		r.play(cn::Steps{}.up(kAuditionColumn, r.rows.empty));
		expect(Run::drum_order()).to_equal(start);
	});

	it("replaces the drum of the one auditioned row with a new one of the type pressed, the row's place and notes kept", _ {
		Run r{ic::SongKind::KIT};
		const std::vector<int64_t> start = Run::drum_order();
		const std::vector<ic::NoteKey> notes = Run::notes();
		r.play(cn::Steps{}.down(kAuditionColumn, r.rows.r1).tap(ButtonId::Cv).up(kAuditionColumn, r.rows.r1));
		expect(Run::drum_order().size()).to_equal(start.size());
		NoteRow& row = Run::clip().noteRows[1];
		expect(row.drum).not_().to_be_null();
		if (row.drum != nullptr) {
			expect(static_cast<int32_t>(row.drum->type)).to_equal(static_cast<int32_t>(DrumType::GATE));
			expect(static_cast<int64_t>(*row.drum->id())).not_().to_equal(start[1]);
		}
		expect(row.notes().size()).to_be_greater_than(size_t{0});
		expect(Run::drum_order()[0]).to_equal(start[0]);
		expect(Run::drum_order()[2]).to_equal(start[2]);
	});

	// ---- deleting kit rows -----------------------------------------------------------------------------------------

	it("deletes the row of a held note pad with SAVE, the other rows and their notes staying, and undo brings the row back", _ {
		Run r{ic::SongKind::KIT};
		const std::vector<int64_t> start = Run::drum_order();
		const std::vector<ic::NoteKey> notes = Run::notes();
		const int64_t gone = start[1];
		actionLogger.deleteAllLogs();
		r.play(cn::Steps{}.down(5, r.rows.r1).tap(ButtonId::Save).up(5, r.rows.r1));
		std::vector<int64_t> expected = start;
		expected.erase(expected.begin() + 1);
		expect(Run::drum_order()).to_equal(expected);
		for (const ic::NoteKey& n : Run::notes()) {
			expect(static_cast<int64_t>(std::get<0>(n)) - 10000).not_().to_equal(gone);
		}
		const ib::UndoRedo walk = ib::undo_all_then_redo_all();
		expect(walk.drums_after_undo).to_equal(start);
		expect(walk.after_undo).to_equal(notes);
		expect(walk.drums_after_redo).to_equal(expected);
	});

	it("keeps the last row: SAVE with a note held deletes nothing from a kit of one row", _ {
		Run r{ic::SongKind::KIT};
		// The rows keep their places on the pads when one goes, so the first two rows go from their own pad rows and the
		// third stays.
		r.play(cn::Steps{}.down(5, r.rows.r0).tap(ButtonId::Save).up(5, r.rows.r0));
		r.play(cn::Steps{}.down(5, r.rows.r1).tap(ButtonId::Save).up(5, r.rows.r1));
		const std::vector<int64_t> one = Run::drum_order();
		expect(one.size()).to_equal(size_t{1});
		r.play(cn::Steps{}.down(5, r.rows.r2).tap(ButtonId::Save).up(5, r.rows.r2));
		expect(Run::drum_order()).to_equal(one);
	});

	// ---- scale mode --------------------------------------------------------------------------------------------

	it("toggles scale mode with a short press of SCALE and changes no note, each toggle an undo step of its own", _ {
		Run r{ic::SongKind::SYNTH};
		const std::vector<ic::NoteKey> notes = Run::notes();
		expect(Run::clip().in_scale_mode()).to_be_true();
		r.play(cn::Steps{}.pad(0, r.rows.empty));
		expect(Run::undo_depth()).to_equal(1);
		r.play(cn::Steps{}.tap(ButtonId::Scale));
		expect(Run::clip().in_scale_mode()).to_be_false();
		expect(Run::undo_depth()).to_equal(2);
		r.play(cn::Steps{}.tap(ButtonId::Scale));
		expect(Run::clip().in_scale_mode()).to_be_true();
		expect(Run::undo_depth()).to_equal(3);
		expect(Run::notes().size()).to_equal(notes.size() + 1);
	});

	it("does not toggle scale mode when SCALE is held past a short press", _ {
		Run r{ic::SongKind::SYNTH};
		r.play(cn::Steps{}.hold(ButtonId::Scale).idle(600).release(ButtonId::Scale));
		expect(Run::clip().in_scale_mode()).to_be_true();
	});

	it("refuses scale mode on a kit: the clip's mode, rows and notes are untouched", _ {
		Run r{ic::SongKind::KIT};
		const std::vector<int64_t> drums = Run::drum_order();
		const std::vector<ic::NoteKey> notes = Run::notes();
		const bool in_scale = Run::clip().in_scale_mode();
		r.play(cn::Steps{}.pad(0, r.rows.r0));
		expect(Run::undo_depth()).to_equal(1);
		r.play(cn::Steps{}.tap(ButtonId::Scale));
		// A kit has no scale to change, so the undo log is kept.
		expect(Run::undo_depth()).to_equal(1);
		expect(Run::clip().in_scale_mode()).to_equal(in_scale);
		expect(Run::drum_order()).to_equal(drums);
		expect(Run::notes().size()).to_equal(notes.size() + 1);
	});

	it("makes the pitch of the one auditioned row the song's root with SCALE, the row keeping its pitch under its pad", _ {
		Run r{ic::SongKind::SYNTH};
		const int32_t pitch = Run::clip().getYNoteFromYDisplay(r.rows.r2, currentSong);
		r.play(cn::Steps{}.down(kAuditionColumn, r.rows.r2).tap(ButtonId::Scale).up(kAuditionColumn, r.rows.r2));
		const int32_t root = static_cast<int32_t>(currentSong->project.scale.key.root);
		expect(same_pitch_class(root, pitch)).to_equal(0);
		expect(Run::clip().in_scale_mode()).to_be_true();
		expect(Run::clip().getYNoteFromYDisplay(r.rows.r2, currentSong)).to_equal(pitch);
		expect(Run::undo_depth()).to_equal(1); // the root's step
	});

	it("makes the root the pitch of the pad pressed while SCALE is held alone, and the release does not toggle scale mode", _ {
		Run r{ic::SongKind::SYNTH};
		const int32_t pitch = Run::clip().getYNoteFromYDisplay(r.rows.r1, currentSong);
		r.play(cn::Steps{}.hold(ButtonId::Scale).pad(kAuditionColumn, r.rows.r1).release(ButtonId::Scale).idle(200));
		expect(same_pitch_class(static_cast<int32_t>(currentSong->project.scale.key.root), pitch)).to_equal(0);
		expect(Run::clip().in_scale_mode()).to_be_true();
	});

	it("enters scale mode on an audition's pitch from outside it, the pitch as the root", _ {
		Run r{ic::SongKind::SYNTH};
		// The rows slide to their new places before pads are taken again.
		r.play(cn::Steps{}.tap(ButtonId::Scale).idle(400));
		expect(Run::clip().in_scale_mode()).to_be_false();
		const int32_t pitch = Run::clip().getYNoteFromYDisplay(r.rows.r1, currentSong);
		r.play(cn::Steps{}.down(kAuditionColumn, r.rows.r1).tap(ButtonId::Scale).up(kAuditionColumn, r.rows.r1));
		expect(Run::clip().in_scale_mode()).to_be_true();
		expect(same_pitch_class(static_cast<int32_t>(currentSong->project.scale.key.root), pitch)).to_equal(0);
	});

	it("lets go of the held notes when SCALE is pressed, so a quick release of the pad deletes nothing", _ {
		Run r{ic::SongKind::SYNTH};
		const std::vector<ic::NoteKey> notes = Run::notes();
		// Square 2 of the first row holds a note: a tap on it would delete it.
		r.play(cn::Steps{}.down(2, r.rows.r0).tap(ButtonId::Scale));
		expect(deluge::gui::ui::shared_note_edit_session().count()).to_equal(size_t{0});
		r.play(cn::Steps{}.up(2, r.rows.r0).idle(400));
		expect(Run::notes()).to_equal(notes);
		// A pad write after it works: no press is left held.
		r.play(cn::Steps{}.pad(0, r.rows.empty));
		expect(Run::notes().size()).to_equal(notes.size() + 1);
	});

	it("writes nothing for an edit pad pressed while SCALE is held alone", _ {
		Run r{ic::SongKind::SYNTH};
		const std::vector<ic::NoteKey> notes = Run::notes();
		r.play(cn::Steps{}.hold(ButtonId::Scale).pad(4, r.rows.empty).pad(6, r.rows.r1).idle(600).release(ButtonId::Scale));
		expect(Run::notes()).to_equal(notes);
	});

	it("opens the scale list for SHIFT and SCALE in scale mode and leaves the mode as it was", _ {
		Run r{ic::SongKind::SYNTH};
		r.play(cn::Steps{}.chord({ButtonId::Shift}, ButtonId::Scale));
		expect(Run::clip().in_scale_mode()).to_be_true();
		r.play(cn::Steps{}.back());
		expect(Run::clip().in_scale_mode()).to_be_true();
	});
});
// NOLINTEND(readability-function-cognitive-complexity)
// clang-format on

DELUGE_SPEC(instrument_clip_rows_behaviour_spec, instrument_clip_rows_behaviour_spec_body)
