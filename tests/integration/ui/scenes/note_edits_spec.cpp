/// @file
/// @brief The note Edits by id: the row bridge's RowTarget, SetRowNotes (a row's notes as they were, a gone melodic row
///        made again at its y under its id) and the guard that holds the engine's own note records off while an Edit
///        applies.

#include "gui/ui/ui.h"
#include "gui/views/instrument_clip_view.h"
#include "model/action/action.h"
#include "model/action/action_logger.h"
#include "model/clip/instrument_clip.h"
#include "model/edits/row_notes.h"
#include "model/note/note_row.h"
#include "model/project_bridge/row_stack.h"
#include "model/project_bridge/row_target.h"
#include "model/song/song.h"

#include "support/pattern_card.h"
#include "support/song_fixture.h"

#include "cppspec.hpp"

#include "support/spec_main.h"

#include <cstddef>
#include <cstdint>

using namespace deluge::ui::scenes;
using deluge::edits::Context;
using deluge::edits::Inverse;
using deluge::edits::SetRowNotes;
using deluge::project::NoteRowAddress;

namespace {

/// The address of @p f's clip's row at @p y.
NoteRowAddress row_address(spec::SongFixture& f, int32_t y) {
	NoteRow* row = f.clip->getNoteRowForYNote(y);
	return row != nullptr ? deluge::bridge::address_of(*f.clip, *row).value_or(NoteRowAddress{}) : NoteRowAddress{};
}

/// How many notes @p f's clip's row at @p y holds (0 when there is no row there).
std::size_t notes_at(spec::SongFixture& f, int32_t y) {
	NoteRow* row = f.clip->getNoteRowForYNote(y);
	return row != nullptr ? row->notes.size() : 0;
}

/// How many of @p f's clip's rows are at @p y.
std::size_t rows_at(spec::SongFixture& f, int32_t y) {
	std::size_t count = 0;
	for (NoteRow& row : f.clip->noteRows) {
		count += row.y() == y ? 1 : 0;
	}
	return count;
}

/// Takes @p f's clip's row at @p y out, as the scale regroup drops a merged-away row.
void remove_row(spec::SongFixture& f, int32_t y) {
	int32_t index = 0;
	NoteRow* row = f.clip->getNoteRowForYNote(y, &index);
	if (row != nullptr) {
		(void)f.clip->detachNoteRowAtIndex(index); // the row and its record go; its id with them
	}
}

/// Applies @p edit, expecting success, and hands back its inverse.
Inverse applied(Context& ctx, deluge::edits::ReversibleEdit& edit) {
	auto inverse = edit.apply(ctx);
	return inverse ? std::move(*inverse) : Inverse{};
}

} // namespace

// clang-format off
describe note_edits("the note Edits and their inverses", ${
	it("restores a row's notes from a snapshot by id, and its inverse puts them back", _ {
		spec::SongFixture f = spec::make_synth_song();
		spec::add_note(f.clip, 60, 0, 12);
		const NoteRowAddress address = row_address(f, 60);
		const std::optional<deluge::bridge::RowTarget> target = deluge::bridge::row_target(*f.song, address);
		expect(target.has_value()).to_equal(true);
		if (!target) {
			return;
		}
		Inverse before = SetRowNotes::of(*target);
		spec::add_note(f.clip, 60, 24, 12);
		expect(notes_at(f, 60)).to_equal(std::size_t{2});
		Context ctx{*f.song, f.song->project};
		Inverse redo = applied(ctx, *before);
		expect(notes_at(f, 60)).to_equal(std::size_t{1});
		Inverse again = applied(ctx, *redo);
		expect(notes_at(f, 60)).to_equal(std::size_t{2});
	});

	it("makes a gone melodic row again at its y under its id, with its notes", _ {
		spec::SongFixture f = spec::make_synth_song();
		spec::add_note(f.clip, 62, 0, 12);
		const NoteRowAddress address = row_address(f, 62);
		const std::optional<deluge::bridge::RowTarget> target = deluge::bridge::row_target(*f.song, address);
		expect(target.has_value()).to_equal(true);
		if (!target) {
			return;
		}
		Inverse before = SetRowNotes::of(*target);
		remove_row(f, 62);
		expect(deluge::bridge::row_target(*f.song, address).has_value()).to_equal(false);
		Context ctx{*f.song, f.song->project};
		Inverse redo = applied(ctx, *before);
		const std::optional<deluge::bridge::RowTarget> back = deluge::bridge::row_target(*f.song, address);
		expect(back.has_value()).to_equal(true);
		if (back) {
			expect(back->y).to_equal(62);
		}
		expect(notes_at(f, 62)).to_equal(std::size_t{1});
		expect(rows_at(f, 62)).to_equal(std::size_t{1});
	});

	it("refuses to make a gone row again where another row holds its y", _ {
		spec::SongFixture f = spec::make_synth_song();
		spec::add_note(f.clip, 62, 0, 12);
		const NoteRowAddress address = row_address(f, 62);
		const std::optional<deluge::bridge::RowTarget> target = deluge::bridge::row_target(*f.song, address);
		expect(target.has_value()).to_equal(true);
		if (!target) {
			return;
		}
		Inverse before = SetRowNotes::of(*target);
		remove_row(f, 62);
		spec::add_note(f.clip, 62, 48, 12); // another row at the y, under a new id
		Context ctx{*f.song, f.song->project};
		const auto result = before->apply(ctx);
		expect(result.has_value()).to_equal(false);
		expect(rows_at(f, 62)).to_equal(std::size_t{1});
	});

	it("records no note snapshot of the engine's own while an Edit applies", _ {
		spec::SongFixture f = spec::make_synth_song();
		spec::add_note(f.clip, 60, 0, 12);
		actionLogger.deleteAllLogs();
		setRootUILowLevel(&instrumentClipView); // a step opens only under a root view, as on the device
		Action* step = actionLogger.getNewAction(ActionType::NOTE_EDIT, ActionAddition::NOT_ALLOWED);
		expect(step).not_().to_be_null();
		NoteRow* row = f.clip->getNoteRowForYNote(60);
		if (step == nullptr || row == nullptr) {
			return;
		}
		{
			deluge::edits::NoteRecordsByEdit quiet;
			(void)step->recordNoteArrayChangeDefinitely(f.clip, f.clip->getNoteRowId(row, 0), &row->notes, false);
		}
		expect(step->firstConsequence).to_be_null();
		actionLogger.deleteAllLogs();
	});
});
// clang-format on

DELUGE_SPEC(note_edits_spec, note_edits)
