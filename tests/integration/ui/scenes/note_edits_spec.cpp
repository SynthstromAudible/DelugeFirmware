/// @file
/// @brief The note Edits by id: the row bridge's RowTarget, SetRowNotes (a row's notes as they were, a gone melodic row
///        made again at its y under its id) and the guard that holds the engine's own note records off while an Edit
///        applies.

#include "gui/ui/ui.h"
#include "gui/views/instrument_clip_view.h"
#include "model/action/action.h"
#include "model/action/action_logger.h"
#include "model/clip/instrument_clip.h"
#include "model/edits/row_mute.h"
#include "model/edits/row_notes.h"
#include "model/edits/row_state.h"
#include "model/note/note_row.h"
#include "model/project_bridge/row_stack.h"
#include "model/project_bridge/row_target.h"
#include "model/song/song.h"
#include "processing/sound/sound_drum.h"

#include "support/pattern_card.h"
#include "support/song_fixture.h"

#include "cppspec.hpp"

#include "support/spec_main.h"

#include <cstddef>
#include <cstdint>

using namespace deluge::ui::scenes;
using deluge::edits::Context;
using deluge::edits::Inverse;
using deluge::edits::SetRowMute;
using deluge::edits::SetRowNotes;
using deluge::edits::SetRowsNotes;
using deluge::edits::SetRowState;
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
	it("sets several rows' notes and back, making a gone row again at its y under its id", _ {
		spec::SongFixture f = spec::make_synth_song();
		spec::add_note(f.clip, 60, 0, 12);
		spec::add_note(f.clip, 62, 0, 12);
		const NoteRowAddress low = row_address(f, 60);
		const NoteRowAddress high = row_address(f, 62);
		const deluge::project::NoteRowId ids[] = {low.row, high.row, low.row};
		Inverse before = SetRowsNotes::of(*f.clip, ids);
		expect(before.get()).not_().to_be_null();
		spec::add_note(f.clip, 60, 24, 12);
		spec::add_note(f.clip, 62, 24, 12);
		remove_row(f, 62);
		Context ctx{*f.song, f.song->project};
		Inverse redo = applied(ctx, *before);
		expect(notes_at(f, 60)).to_equal(std::size_t{1});
		expect(notes_at(f, 62)).to_equal(std::size_t{1});
		expect(rows_at(f, 62)).to_equal(std::size_t{1});
		expect(deluge::bridge::row_target(*f.song, high).has_value()).to_equal(true);
		Inverse again = applied(ctx, *redo);
		expect(notes_at(f, 60)).to_equal(std::size_t{2});
	});

	it("mutes and unmutes a melodic row and a kit row, its inverse the state before", _ {
		spec::SongFixture f = spec::make_synth_song();
		spec::add_note(f.clip, 60, 0, 12);
		const NoteRowAddress address = row_address(f, 60);
		Context ctx{*f.song, f.song->project};
		SetRowMute mute{address, true};
		Inverse unmute = applied(ctx, mute);
		expect(f.clip->getNoteRowForYNote(60)->muted()).to_equal(true);
		Inverse remute = applied(ctx, *unmute);
		expect(f.clip->getNoteRowForYNote(60)->muted()).to_equal(false);

		spec::SongFixture k = spec::make_kit_song();
		SoundDrum* drum = spec::add_drum<SoundDrum>(k);
		NoteRow* row = k.clip->getNoteRowForDrum(drum);
		expect(row).not_().to_be_null();
		if (row == nullptr) {
			return;
		}
		const std::optional<NoteRowAddress> kit_address = deluge::bridge::address_of(*k.clip, *row);
		expect(kit_address.has_value()).to_equal(true);
		if (!kit_address) {
			return;
		}
		Context kit_ctx{*k.song, k.song->project};
		SetRowMute kit_mute{*kit_address, true};
		Inverse kit_unmute = applied(kit_ctx, kit_mute);
		expect(k.clip->getNoteRowForDrum(drum)->muted()).to_equal(true);
		Inverse kit_again = applied(kit_ctx, *kit_unmute);
		expect(k.clip->getNoteRowForDrum(drum)->muted()).to_equal(false);
	});

	it("restores a row's defaults with its notes, and takes away a row an edit made", _ {
		spec::SongFixture f = spec::make_synth_song();
		spec::add_note(f.clip, 60, 0, 12);
		const NoteRowAddress address = row_address(f, 60);
		const std::optional<deluge::bridge::RowTarget> target = deluge::bridge::row_target(*f.song, address);
		expect(target.has_value()).to_equal(true);
		if (!target) {
			return;
		}
		Inverse before = SetRowState::of(*target);
		const uint8_t probability = target->row->probabilityValue;
		target->row->probabilityValue = static_cast<uint8_t>(probability == 5 ? 6 : 5);
		spec::add_note(f.clip, 60, 24, 12);
		Context ctx{*f.song, f.song->project};
		Inverse redo = applied(ctx, *before);
		expect(static_cast<int32_t>(f.clip->getNoteRowForYNote(60)->probabilityValue))
		    .to_equal(static_cast<int32_t>(probability));
		expect(notes_at(f, 60)).to_equal(std::size_t{1});

		// A row made at 64: its state before is "no row there"
		NoteRow* made = f.clip->make_row_at(64);
		expect(made).not_().to_be_null();
		if (made == nullptr) {
			return;
		}
		const NoteRowAddress made_address = row_address(f, 64);
		Inverse none = SetRowState::absent(made_address, 64);
		Inverse back = applied(ctx, *none);
		expect(rows_at(f, 64)).to_equal(std::size_t{0});
		Inverse made_again = applied(ctx, *back);
		expect(rows_at(f, 64)).to_equal(std::size_t{1});
		expect(deluge::bridge::row_target(*f.song, made_address).has_value()).to_equal(true);
	});
});
// clang-format on

DELUGE_SPEC(note_edits_spec, note_edits)
