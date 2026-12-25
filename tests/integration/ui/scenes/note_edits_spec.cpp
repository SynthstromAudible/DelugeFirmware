/// @file
/// @brief The note Edits by id: the row bridge's RowTarget, SetRowsNotes (rows' notes as they were, a gone melodic row
///        made again at its y under its id) and the guard that holds the engine's own note records off while an Edit
///        applies.

#include "definitions_cxx.hpp"
#include "gui/ui/ui.h"
#include "gui/views/instrument_clip_root.h"
#include "gui/views/session_root.h"
#include "model/action/action.h"
#include "model/action/action_logger.h"
#include "model/clip/audio_clip.h"
#include "model/clip/instrument_clip.h"
#include "model/edits/clip_length.h"
#include "model/edits/edit.h"
#include "model/edits/note_params.h"
#include "model/edits/pad_notes.h"
#include "model/edits/quantize_row.h"
#include "model/edits/record_note.h"
#include "model/edits/repeat_note_edit.h"
#include "model/edits/reversible_edit.h"
#include "model/edits/row_mute.h"
#include "model/edits/row_notes.h"
#include "model/edits/row_state.h"
#include "model/edits/square.h"
#include "model/instrument/instrument.h"
#include "model/model_stack.h"
#include "model/note/note.h"
#include "model/note/note_row.h"
#include "model/project_bridge/row_stack.h"
#include "model/project_bridge/row_target.h"
#include "model/song/song.h"
#include "modulation/action/action_type.h"
#include "processing/sound/sound_drum.h"
#include "project/clip_address.h"
#include "project/iterance.h"
#include "project/lane_write_scope.h"
#include "project/note_address.h"
#include "project/note_params.h"
#include "project/note_probability.h"
#include "project/topology/ids.h"
#include "util/structural_edit_probe.h"

#include "support/pattern_card.h"
#include "support/song_fixture.h"

#include <cstddef>
#include <cstdint>
#include <iterator>
#include <optional>
#include <utility>
#include <vector>

#include "cppspec.hpp"
#include "support/spec_main.h"

using namespace deluge::ui::scenes;
using deluge::edits::classify_square;
using deluge::edits::Context;
using deluge::edits::Inverse;
using deluge::edits::PlaceNote;
using deluge::edits::QuantizeRow;
using deluge::edits::RemoveNotes;
using deluge::edits::SetNoteLength;
using deluge::edits::SetNoteParams;
using deluge::edits::SetNoteVelocities;
using deluge::edits::SetRowMute;
using deluge::edits::SetRowParams;
using deluge::edits::SetRowsNotes;
using deluge::edits::SetRowState;
using deluge::edits::SquareKind;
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
	return row != nullptr ? row->notes().size() : 0;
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

/// Applies @p edit in a NOTE_EDIT step of its own, @p f's song current and the session view up, as a press does.
Error stepped(spec::SongFixture& f, deluge::edits::ReversibleEdit& edit) {
	spec::make_current(f.song);
	if (getRootUI() != &sessionView) {
		changeRootUI(&sessionView);
	}
	Context ctx{*f.song, f.song->project};
	return deluge::edits::apply(
	    ctx, edit, deluge::edits::StepOpening{.type = ActionType::NOTE_EDIT, .addition = ActionAddition::NOT_ALLOWED});
}

/// Undoes the newest step.
bool undo() {
	return actionLogger.revert(BEFORE, false, false);
}

/// The steps and the current song let go of, at a leg's end.
void let_go() {
	actionLogger.deleteAllLogs();
	spec::make_current(nullptr);
}

Note& note_at(spec::SongFixture& f, int32_t y, int32_t index) {
	return f.clip->getNoteRowForYNote(y)->write_notes()[index];
}

deluge::project::NoteParamChange turn(deluge::project::NoteParam param, int32_t offset) {
	return {.param = param, .offset = offset};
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
		const deluge::project::NoteRowId ids[] = {address.row};
		Inverse before = SetRowsNotes::of(*target->clip, ids);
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
		const deluge::project::NoteRowId ids[] = {address.row};
		Inverse before = SetRowsNotes::of(*target->clip, ids);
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
		const deluge::project::NoteRowId ids[] = {address.row};
		Inverse before = SetRowsNotes::of(*target->clip, ids);
		remove_row(f, 62);
		spec::add_note(f.clip, 62, 48, 12); // another row at the y, under a new id
		Context ctx{*f.song, f.song->project};
		const auto result = before->apply(ctx);
		expect(result.has_value()).to_equal(false);
		expect(rows_at(f, 62)).to_equal(std::size_t{1});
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
	it("turns one note's probability, latching first to an equal one before it", _ {
		spec::SongFixture f = spec::make_synth_song();
		spec::add_note(f.clip, 60, 0, 12);
		spec::add_note(f.clip, 60, 24, 12);
		note_at(f, 60, 0).probability = static_cast<uint8_t>(10);
		note_at(f, 60, 1).probability = static_cast<uint8_t>(10);
		const deluge::project::NoteSpan second{.row = row_address(f, 60), .pos = 24};
		Context ctx{*f.song, f.song->project};
		SetNoteParams latch{{&second, 1}, turn(deluge::project::NoteParam::PROBABILITY, 1)};
		Inverse undo = applied(ctx, latch);
		expect(note_at(f, 60, 1).probability).to_equal(10 | 128);
		expect(note_at(f, 60, 0).probability).to_equal(10);
		SetNoteParams up{{&second, 1}, turn(deluge::project::NoteParam::PROBABILITY, 1)};
		Inverse undo_up = applied(ctx, up);
		expect(note_at(f, 60, 1).probability).to_equal(11);
		Inverse redo = applied(ctx, *undo_up);
		expect(note_at(f, 60, 1).probability).to_equal(10 | 128);
	});

	it("turns several notes from the leftmost's value, latching the others to it", _ {
		spec::SongFixture f = spec::make_synth_song();
		spec::add_note(f.clip, 60, 0, 12);
		spec::add_note(f.clip, 62, 24, 12);
		note_at(f, 60, 0).probability = static_cast<uint8_t>(10);
		note_at(f, 62, 0).probability = static_cast<uint8_t>(5);
		const deluge::project::NoteSpan spans[] = {{.row = row_address(f, 62), .pos = 24},
		                                           {.row = row_address(f, 60), .pos = 0}};
		Context ctx{*f.song, f.song->project};
		SetNoteParams down{spans, turn(deluge::project::NoteParam::PROBABILITY, -1)};
		Inverse undo = applied(ctx, down);
		expect(note_at(f, 60, 0).probability).to_equal(9);
		expect(note_at(f, 62, 0).probability).to_equal(9 | 128);
		Inverse redo = applied(ctx, *undo);
		expect(note_at(f, 60, 0).probability).to_equal(10);
		expect(note_at(f, 62, 0).probability).to_equal(5);
	});

	it("turns one value as a single note's probability: from a percentage, latching first to an equal one before it", _ {
		spec::SongFixture f = spec::make_synth_song();
		spec::add_note(f.clip, 60, 0, 12);
		note_at(f, 60, 0).probability = static_cast<uint8_t>(10);
		const deluge::project::NoteParamChange up = turn(deluge::project::NoteParam::PROBABILITY, 1);

		const std::optional<deluge::edits::NoteParamTurn> latch = deluge::edits::note_value_turn(*f.clip, 10, 24, true, up);
		expect(latch.has_value()).to_be_true();
		if (latch.has_value()) {
			expect(latch->value).to_equal(10 | 128);
			expect(latch->shown).to_equal(10 | 128);
			expect(latch->latched).to_be_true();
			expect(latch->latch_others).to_be_false();
		}
		const std::optional<deluge::edits::NoteParamTurn> shown =
		    deluge::edits::note_value_turn(*f.clip, 10 | 128, 24, true, up, /*changes=*/false);
		expect(shown.has_value()).to_be_true();
		if (shown.has_value()) {
			expect(shown->shown).to_equal(10);
			expect(shown->latched).to_be_true();
			expect(shown->value).to_equal(10 | 128);
		}
	});

	it("turns one value as several notes' leftmost, the others latching to it", _ {
		spec::SongFixture f = spec::make_synth_song();
		const deluge::project::NoteParamChange down = turn(deluge::project::NoteParam::PROBABILITY, -1);

		const std::optional<deluge::edits::NoteParamTurn> several =
		    deluge::edits::note_value_turn(*f.clip, 10 | 128, 48, false, down);
		expect(several.has_value()).to_be_true();
		if (several.has_value()) {
			expect(several->value).to_equal(9);
			expect(several->shown).to_equal(9);
			expect(several->latched).to_be_false();
			expect(several->latch_others).to_be_true();
			expect(several->leftmost).to_equal(48);
		}
		const std::optional<deluge::edits::NoteParamTurn> top = deluge::edits::note_value_turn(
		    *f.clip, deluge::project::kProbabilityValueCount, 48, false, turn(deluge::project::NoteParam::PROBABILITY, 1));
		expect(top.has_value()).to_be_true();
		if (top.has_value()) {
			expect(top->value).to_equal(deluge::project::kProbabilityValueCount);
			expect(top->latch_others).to_be_false();
		}
		expect(deluge::edits::note_value_turn(*f.clip, 64, 0, true, turn(deluge::project::NoteParam::VELOCITY, 1))
		           .has_value())
		    .to_be_false();
	});

	it("steps iterance through its presets, stopping before custom when told to", _ {
		spec::SongFixture f = spec::make_synth_song();
		spec::add_note(f.clip, 60, 0, 12);
		const deluge::project::NoteSpan span{.row = row_address(f, 60), .pos = 0};
		Context ctx{*f.song, f.song->project};
		SetNoteParams first{{&span, 1}, turn(deluge::project::NoteParam::ITERANCE, 1)};
		Inverse undo = applied(ctx, first);
		expect(note_at(f, 60, 0).iterance.preset_index()).to_equal(1);
		note_at(f, 60, 0).iterance = deluge::project::Iterance::from_preset_index(deluge::project::kIterancePresetCount);
		SetNoteParams held{{&span, 1}, {.param = deluge::project::NoteParam::ITERANCE, .offset = 1, .through_custom = false}};
		Inverse undo_held = applied(ctx, held);
		expect(note_at(f, 60, 0).iterance.preset_index()).to_equal(deluge::project::kIterancePresetCount);
		SetNoteParams through{{&span, 1}, turn(deluge::project::NoteParam::ITERANCE, 1)};
		Inverse undo_through = applied(ctx, through);
		expect(note_at(f, 60, 0).iterance.preset_index()).to_equal(deluge::project::kCustomIterancePreset);
	});

	it("turns a note's copy on every wrap-edit screen with it", _ {
		spec::SongFixture f = spec::make_synth_song();
		const int32_t half = f.clip->loopLength() / 2;
		spec::add_note(f.clip, 60, 0, 12);
		spec::add_note(f.clip, 60, half, 12);
		f.clip->wrapEditing = true;
		f.clip->wrapEditLevel = half;
		const int32_t velocity = note_at(f, 60, 1).velocity;
		const deluge::project::NoteSpan span{.row = row_address(f, 60), .pos = static_cast<uint32_t>(half)};
		Context ctx{*f.song, f.song->project};
		SetNoteParams louder{{&span, 1}, turn(deluge::project::NoteParam::VELOCITY, -7)};
		Inverse undo = applied(ctx, louder);
		expect(note_at(f, 60, 0).velocity).to_equal(velocity - 7);
		expect(note_at(f, 60, 1).velocity).to_equal(velocity - 7);
		Inverse redo = applied(ctx, *undo);
		expect(note_at(f, 60, 0).velocity).to_equal(velocity);
	});

	it("sets velocities outright, and back", _ {
		spec::SongFixture f = spec::make_synth_song();
		spec::add_note(f.clip, 60, 0, 12);
		spec::add_note(f.clip, 60, 24, 12);
		const int32_t velocity = note_at(f, 60, 1).velocity;
		Context ctx{*f.song, f.song->project};
		SetNoteVelocities ramp{row_address(f, 60), {{.pos = 0, .velocity = 20}, {.pos = 24, .velocity = 40}}};
		Inverse undo = applied(ctx, ramp);
		expect(note_at(f, 60, 0).velocity).to_equal(20);
		expect(note_at(f, 60, 1).velocity).to_equal(40);
		Inverse redo = applied(ctx, *undo);
		expect(note_at(f, 60, 1).velocity).to_equal(velocity);
	});

	it("sets a pitch's row value, undo taking away the row it made", _ {
		spec::SongFixture f = spec::make_synth_song();
		spec::add_note(f.clip, 60, 0, 12);
		Context ctx{*f.song, f.song->project};

		const deluge::project::PitchRow pitch{.clip = row_address(f, 60).clip, .pitch = 64};
		SetRowParams fill{pitch, deluge::project::RowParamChange{.param = deluge::project::RowParam::FILL, .offset = 1}};
		Inverse unmade = applied(ctx, fill);
		expect(rows_at(f, 64)).to_equal(std::size_t{1});
		expect(static_cast<int32_t>(f.clip->getNoteRowForYNote(64)->fillValue))
		    .to_equal(std::to_underlying(deluge::project::FillMode::OFF) + 1);
		Inverse remade = applied(ctx, *unmade);
		expect(rows_at(f, 64)).to_equal(std::size_t{0});
	});
	it("humanizes the same way twice from the same seed, and undoes back", _ {
		spec::SongFixture f = spec::make_synth_song();
		for (int32_t pos = 0; pos < 8 * 24; pos += 24) {
			spec::add_note(f.clip, 60, pos, 12);
		}
		const auto positions = [&] {
			std::vector<int32_t> out;
			for (const Note& note : f.clip->getNoteRowForYNote(60)->notes()) {
				out.push_back(note.pos);
			}
			return out;
		};
		const std::vector<int32_t> original = positions();
		QuantizeRow first{row_address(f, 60), 96, -10, 12345};
		expect(stepped(f, first)).to_equal(Error::NONE);
		const std::vector<int32_t> humanized = positions();
		expect(humanized).not_().to_equal(original);
		expect(undo()).to_be_true();
		expect(positions()).to_equal(original);
		QuantizeRow again{row_address(f, 60), 96, -10, 12345};
		expect(stepped(f, again)).to_equal(Error::NONE);
		expect(positions()).to_equal(humanized);
		let_go();
	});
	it("refuses rows it cannot have before making any, nothing changed", _ {
		spec::SongFixture f = spec::make_synth_song();
		spec::add_note(f.clip, 60, 0, 12);
		spec::add_note(f.clip, 62, 0, 12);
		const NoteRowAddress low = row_address(f, 60);
		const NoteRowAddress high = row_address(f, 62);
		std::vector<SetRowsNotes::Row> rows;
		rows.push_back({.id = low.row, .y = 64, .kit = false, .notes = {}});
		rows.push_back({.id = high.row, .y = 64, .kit = false, .notes = {}});
		remove_row(f, 60);
		remove_row(f, 62);
		SetRowsNotes both{deluge::project::ClipAddress{f.clip->id()}, std::move(rows)};
		Context ctx{*f.song, f.song->project};
		const auto result = both.apply(ctx);
		expect(result.has_value()).to_be_false();
		expect(rows_at(f, 64)).to_equal(std::size_t{0});
	});
	it("classifies a square as getSquareType reads it, writing nothing", _ {
		spec::SongFixture f = spec::make_synth_song();
		spec::add_note(f.clip, 60, 0, 12);
		spec::add_note(f.clip, 60, 24, 48);
		NoteRow& row = *f.clip->getNoteRowForYNote(60);
		const int32_t loop = f.clip->loopLength();
		expect(std::to_underlying(classify_square(row, loop, 0, 6, true).kind))
		    .to_equal(std::to_underlying(SquareKind::HEAD));
		const auto blurred = classify_square(row, loop, 0, 48, true);
		expect(std::to_underlying(blurred.kind)).to_equal(std::to_underlying(SquareKind::BLURRED));
		expect(blurred.first).to_equal(0);
		expect(blurred.last).to_equal(24);
		expect(std::to_underlying(classify_square(row, loop, 30, 6, true).kind))
		    .to_equal(std::to_underlying(SquareKind::TAIL));
		expect(std::to_underlying(classify_square(row, loop, 30, 6, false).kind))
		    .to_equal(std::to_underlying(SquareKind::TAIL_CUT));
		const auto after = classify_square(row, loop, 12, 6, true);
		expect(std::to_underlying(after.kind)).to_equal(std::to_underlying(SquareKind::EXTENDABLE));
		expect(after.first).to_equal(0);
		expect(after.note_end).to_equal(12);
		expect(notes_at(f, 60)).to_equal(std::size_t{2});

		spec::add_note(f.clip, 62, loop - 6, 12); // its tail wraps round into the row's start
		NoteRow& wrapped = *f.clip->getNoteRowForYNote(62);
		const auto into = classify_square(wrapped, loop, 0, 3, true);
		expect(std::to_underlying(into.kind)).to_equal(std::to_underlying(SquareKind::TAIL));
		expect(into.note_end).to_equal(6);
		spec::add_note(f.clip, 64, 12, 12);
		expect(std::to_underlying(classify_square(*f.clip->getNoteRowForYNote(64), loop, 0, 6, true).kind))
		    .to_equal(std::to_underlying(SquareKind::EXTENDABLE)); // the last note's end wraps to before the square
		spec::SongFixture empty = spec::make_synth_song();
		NoteRow* none = empty.clip->make_row_at(60);
		expect(none).not_().to_be_null();
		if (none != nullptr) {
			expect(std::to_underlying(classify_square(*none, loop, 0, 6, true).kind))
			    .to_equal(std::to_underlying(SquareKind::EMPTY));
		}
	});
	it("places a note with the instrument's or a given velocity and the row's defaults, and undoes it", _ {
		spec::SongFixture f = spec::make_synth_song();
		spec::add_note(f.clip, 60, 48, 12);
		const NoteRowAddress row = row_address(f, 60);
		PlaceNote place{row, 0, 24, 24};
		expect(stepped(f, place)).to_equal(Error::NONE);
		expect(place.placed().has_value()).to_be_true();
		expect(notes_at(f, 60)).to_equal(std::size_t{2});
		expect(note_at(f, 60, 0).velocity)
		    .to_equal(static_cast<int32_t>(static_cast<Instrument*>(f.clip->output)->defaultVelocity));
		expect(note_at(f, 60, 0).length).to_equal(24);
		PlaceNote given{row, 24, 48, 24, uint8_t{33}};
		expect(stepped(f, given)).to_equal(Error::NONE);
		expect(note_at(f, 60, 1).velocity).to_equal(33);
		expect(note_at(f, 60, 1).length).to_equal(24); // clamped to the gap before the note at 48
		expect(undo()).to_be_true();
		expect(undo()).to_be_true();
		expect(notes_at(f, 60)).to_equal(std::size_t{1});
		let_go();
	});

	it("refuses a place on an occupied square, changing nothing", _ {
		spec::SongFixture f = spec::make_synth_song();
		spec::add_note(f.clip, 60, 0, 12);
		Context ctx{*f.song, f.song->project};
		const int32_t velocity = note_at(f, 60, 0).velocity;
		PlaceNote onto{row_address(f, 60), 0, 12, 24};
		expect(onto.apply(ctx).has_value()).to_be_false();
		expect(notes_at(f, 60)).to_equal(std::size_t{1});
		expect(note_at(f, 60, 0).length).to_equal(12);
		expect(note_at(f, 60, 0).velocity).to_equal(velocity);
		PlaceNote tail{row_address(f, 60), 6, 12, 6}; // into the note's tail, the row allowing tails
		expect(tail.apply(ctx).has_value()).to_be_false();
		expect(notes_at(f, 60)).to_equal(std::size_t{1});
	});

	it("places on a pitch with no row, making the row; undo drops the row with the note", _ {
		spec::SongFixture f = spec::make_synth_song();
		spec::add_note(f.clip, 60, 0, 12);
		PlaceNote place{deluge::project::PitchRow{.clip = row_address(f, 60).clip, .pitch = 64}, 0, 12, 24};
		expect(stepped(f, place)).to_equal(Error::NONE);
		expect(place.made_row()).to_be_true();
		expect(notes_at(f, 64)).to_equal(std::size_t{1});
		expect(undo()).to_be_true();
		expect(rows_at(f, 64)).to_equal(std::size_t{0});
		let_go();
	});

	it("cuts a tail on a row with no tails, and places every screen's copy while wrap-editing", _ {
		spec::SongFixture k = spec::make_kit_song();
		SoundDrum* drum = spec::add_drum<SoundDrum>(k);
		NoteRow* drum_row = k.clip->getNoteRowForDrum(drum);
		expect(drum_row).not_().to_be_null();
		if (drum_row == nullptr) {
			return;
		}
		const std::optional<NoteRowAddress> address = deluge::bridge::address_of(*k.clip, *drum_row);
		expect(address.has_value()).to_be_true();
		if (!address) {
			return;
		}
		alignas(ModelStackWithNoteRow) char memory[MODEL_STACK_MAX_SIZE];
		ModelStackWithNoteRow* stack = deluge::bridge::row_stack_of(memory, *k.song, *k.clip, *drum_row);
		(void)drum_row->attemptNoteAdd(0, 48, 64, 20, deluge::project::kIteranceOff, 0, stack);
		const bool tails = k.clip->allowNoteTails(stack);
		PlaceNote into{*address, 24, 12, 12};
		const Error placed = stepped(k, into);
		NoteRow* after = k.clip->getNoteRowForDrum(drum);
		if (tails) {
			expect(placed).not_().to_equal(Error::NONE); // a tail with tails allowed: an occupied square
			expect(std::ssize(after->notes())).to_equal(1);
		}
		else {
			expect(after->notes()[0].length).to_equal(24); // cut where the new note starts
			expect(std::ssize(after->notes())).to_equal(2);
			expect(undo()).to_be_true();
			expect(k.clip->getNoteRowForDrum(drum)->notes()[0].length).to_equal(48);
		}
		let_go();

		spec::SongFixture f = spec::make_synth_song();
		const int32_t half = f.clip->loopLength() / 2;
		spec::add_note(f.clip, 60, 12, 6);
		f.clip->wrapEditing = true;
		f.clip->wrapEditLevel = half;
		PlaceNote copies{row_address(f, 60), 0, 6, 6};
		expect(stepped(f, copies)).to_equal(Error::NONE);
		expect(notes_at(f, 60)).to_equal(std::size_t{3}); // at 0, its copy at half, and the note at 12
		expect(undo()).to_be_true();
		expect(notes_at(f, 60)).to_equal(std::size_t{1});
		let_go();
	});

	it("removes a square's notes on every screen and sets a note's length clamped to the next", _ {
		spec::SongFixture f = spec::make_synth_song();
		spec::add_note(f.clip, 60, 0, 6);
		spec::add_note(f.clip, 60, 6, 6);
		spec::add_note(f.clip, 60, 48, 12);
		SetNoteLength longer{row_address(f, 60), 6, 96};
		expect(stepped(f, longer)).to_equal(Error::NONE);
		expect(longer.length_set()).to_equal(42);
		expect(note_at(f, 60, 1).length).to_equal(42);
		expect(undo()).to_be_true();
		expect(note_at(f, 60, 1).length).to_equal(6);
		RemoveNotes square{{.row = row_address(f, 60), .pos = 0, .length = 12}};
		expect(stepped(f, square)).to_equal(Error::NONE);
		expect(notes_at(f, 60)).to_equal(std::size_t{1});
		expect(undo()).to_be_true();
		expect(notes_at(f, 60)).to_equal(std::size_t{3});
		let_go();
	});
	it("moves an audio clip's marker with its length, and undoes both", _ {
		spec::AudioSongFixture f = spec::make_audio_clip_song();
		const uint32_t length = f.clip->loopLength();
		f.clip->sampleHolder.endPos = 1000;
		Context ctx{*f.song, f.song->project};
		// Applied bare, with no step to hold the clip's record: the spec's own writes
		const deluge::project::LaneWriteScope bare{deluge::project::LaneWrite::Fresh};
		deluge::edits::SetAudioClipLength shorter{
		    deluge::project::ClipAddress{f.clip->id()}, length / 2,
		    deluge::edits::AudioMarker{.which = deluge::edits::AudioMarker::Which::END, .pos = 500}};
		Inverse undo = applied(ctx, shorter);
		expect(f.clip->loopLength()).to_equal(length / 2);
		expect(f.clip->sampleHolder.endPos).to_equal(uint64_t{500});
		Inverse redo = applied(ctx, *undo);
		expect(f.clip->loopLength()).to_equal(length);
		expect(f.clip->sampleHolder.endPos).to_equal(uint64_t{1000});
		Inverse again = applied(ctx, *redo);
		expect(f.clip->loopLength()).to_equal(length / 2);
		expect(f.clip->sampleHolder.endPos).to_equal(uint64_t{500});
	});
	it("records a note and its end as exact changes, undone and redone in order", _ {
		spec::SongFixture f = spec::make_synth_song();
		spec::add_note(f.clip, 60, 48, 12);
		const NoteRowAddress row = row_address(f, 60);
		Context ctx{*f.song, f.song->project};
		setRootUILowLevel(&instrumentClipRootView()); // a step opens only under a root view, as on the device
		Action* step = actionLogger.getNewAction(ActionType::RECORD, ActionAddition::NOT_ALLOWED);
		ctx.step = step;
		deluge::edits::RecordNoteOn on{row, 0, 90, false};
		Inverse undo_on = applied(ctx, on);
		expect(notes_at(f, 60)).to_equal(std::size_t{2});
		expect(note_at(f, 60, 0).velocity).to_equal(90);
		const RecordedNoteEnd end{.index = 0, .new_pos = 0, .length = 24, .moves = false};
		deluge::edits::RecordNoteOff off{row, end, 50};
		Inverse undo_off = applied(ctx, off);
		expect(note_at(f, 60, 0).length).to_equal(24);
		expect(static_cast<int32_t>(note_at(f, 60, 0).lift)).to_equal(50);
		// The two as a take: the newer change first
		expect(undo_on->absorb(*undo_off)).to_be_true();
		Inverse redo = applied(ctx, *undo_on);
		expect(notes_at(f, 60)).to_equal(std::size_t{1});
		expect(note_at(f, 60, 0).pos).to_equal(48);
		Inverse again = applied(ctx, *redo);
		expect(notes_at(f, 60)).to_equal(std::size_t{2});
		expect(note_at(f, 60, 0).length).to_equal(24);
		actionLogger.deleteAllLogs();
	});

	it("puts a recorded note back from its own values, whatever the row holds by then", _ {
		spec::SongFixture f = spec::make_synth_song();
		spec::add_note(f.clip, 60, 0, 12);
		const NoteRowAddress row = row_address(f, 60);
		NoteRow& r = *f.clip->getNoteRowForYNote(60);
		NoteVector before = r.notes();
		spec::add_note(f.clip, 60, 48, 12); // the take adds a note
		Context ctx{*f.song, f.song->project};
		deluge::edits::RecordedNotes take{row, deluge::edits::RecordedNotes::diff(before, r.notes())};
		r.write_notes().erase(r.write_notes().begin() + 1, r.write_notes().begin() + 2); // a length change's undo trims it first
		Inverse redo = applied(ctx, take);
		expect(notes_at(f, 60)).to_equal(std::size_t{1});
		Inverse again = applied(ctx, *redo); // the redo has the note's own values
		expect(notes_at(f, 60)).to_equal(std::size_t{2});
		expect(note_at(f, 60, 1).pos).to_equal(48);
	});

	it("moves a reversed take's wrapped note to the row's end under one section", _ {
		spec::SongFixture f = spec::make_synth_song();
		spec::add_note(f.clip, 60, 0, 12);
		spec::add_note(f.clip, 60, 24, 12);
		NoteRow& r = *f.clip->getNoteRowForYNote(60);
		const uint32_t unguarded = deluge::unguardedStructuralEdits(deluge::StructuralContainer::ORDERED_POS_VECTOR);
		deluge::edits::write_recorded_note_end(r, {.index = 0, .new_pos = 90, .length = 6, .moves = true}, 40);
		expect(deluge::unguardedStructuralEdits(deluge::StructuralContainer::ORDERED_POS_VECTOR)).to_equal(unguarded);
		expect(note_at(f, 60, 1).pos).to_equal(90);
		expect(note_at(f, 60, 1).length).to_equal(6);
	});
	it("sets a recording's length with no step to record into, and records it with one", _ {
		spec::SongFixture f = spec::make_synth_song();
		const uint32_t length = f.clip->loopLength();
		Context ctx{*f.song, f.song->project};
		actionLogger.deleteAllLogs();
		expect(deluge::edits::set_recorded_length(ctx, deluge::project::ClipId{f.clip->id()}, length / 2))
		    .to_equal(Error::NONE);
		expect(f.clip->loopLength()).to_equal(length / 2);
		actionLogger.deleteAllLogs();
	});
	it("repeats a square's note on every screen the clip's wrap editing spans", _ {
		spec::SongFixture f = spec::make_synth_song();
		const int32_t half = f.clip->loopLength() / 2;
		spec::add_note(f.clip, 60, 0, 12);
		spec::add_note(f.clip, 60, half, 12);
		f.clip->wrapEditing = true;
		f.clip->wrapEditLevel = half;
		deluge::edits::RepeatNoteEdit repeat{{.row = row_address(f, 60), .pos = 0, .length = 24}, 2};
		expect(stepped(f, repeat)).to_equal(Error::NONE);
		expect(notes_at(f, 60)).to_equal(std::size_t{4}); // a repeat on each of the two screens
		expect(undo()).to_be_true();
		expect(notes_at(f, 60)).to_equal(std::size_t{2});
		let_go();
	});
});
// clang-format on

DELUGE_SPEC(note_edits_spec, note_edits)
