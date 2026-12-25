#include "model/edits/pad_notes.h"

#include "base/error.h"
#include "definitions_cxx.hpp"
#include "model/action/action.h"
#include "model/clip/instrument_clip.h"
#include "model/edits/edit.h"
#include "model/edits/reversible_edit.h"
#include "model/edits/row_notes.h"
#include "model/edits/runtime_follow_ups.h"
#include "model/edits/square.h"
#include "model/instrument/instrument.h"
#include "model/model_stack.h"
#include "model/note/note.h"
#include "model/note/note_row.h"
#include "model/output.h"
#include "model/project_bridge/row_stack.h"
#include "model/project_bridge/row_target.h"
#include "model/song/song.h"
#include "model/topology/track_table.h"
#include "project/note_address.h"
#include "project/note_params.h"
#include "project/topology/ids.h"
#include "util/exceptions.h"

import std.compat;

namespace deluge::edits {

namespace {

/// @brief Takes away a row a refused place made: the song as it was.
void remove_made_row(Context& ctx, ::InstrumentClip& clip, project::NoteRowId id) {
	int32_t place = 0;
	if (clip.find_row(id, &place) != nullptr) {
		model::RecordOperation operation{ctx.song};
		(void)clip.detachNoteRowAtIndex(place);
	}
}

} // namespace

PlaceNote::PlaceNote(project::RowAddress row, int32_t pos, int32_t length, int32_t square_width,
                     std::optional<uint8_t> velocity)
    : row_(row), pos_(pos), length_(length), square_width_(std::max<int32_t>(square_width, 1)), velocity_(velocity) {
	if (const auto* named = std::get_if<project::NoteRowAddress>(&row_)) {
		scope_ = row_scope(*named);
	}
}

std::expected<Inverse, Error> PlaceNote::apply(Context& ctx) {
	const project::ClipId clip_id = std::visit([](const auto& row) { return row.clip; }, row_);
	::InstrumentClip* clip = bridge::instrument_clip_at(ctx.song, clip_id);
	if (clip == nullptr) {
		return std::unexpected(Error::BUG);
	}
	std::optional<project::NoteRowAddress> address;
	if (const auto* named = std::get_if<project::NoteRowAddress>(&row_)) {
		address = *named;
	}
	else {
		const int16_t pitch = std::get<project::PitchRow>(row_).pitch;
		::NoteRow* row = clip->getNoteRowForYNote(pitch);
		if (row == nullptr) {
			{
				// A row made is a structural write: the records and the render's table take it at once
				model::RecordOperation operation{ctx.song};
				row = clip->make_row_at(pitch);
			}
			if (row == nullptr) {
				return std::unexpected(clip->output->type == OutputType::KIT ? Error::BUG : Error::INSUFFICIENT_RAM);
			}
			made_row_ = true;
		}
		address = bridge::address_of(*clip, *row);
	}
	std::optional<bridge::RowTarget> target = address ? bridge::row_target(ctx.song, *address) : std::nullopt;
	if (!target) {
		return std::unexpected(Error::BUG);
	}
	scope_ = row_scope(*address);
	const auto refuse = [&](Error error) -> std::expected<Inverse, Error> {
		if (made_row_) {
			remove_made_row(ctx, *clip, address->row);
			made_row_ = false;
		}
		return std::unexpected(error);
	};
	alignas(ModelStackWithNoteRow) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithNoteRow* stack = bridge::row_stack_of(memory, ctx.song, *clip, *target->row);
	if (stack == nullptr) {
		return refuse(Error::BUG);
	}
	NoteRow& row = *target->row;
	const int32_t loop_length = stack->getLoopLength();
	const bool allow_tails = clip->allowNoteTails(stack);
	const Square square = classify_square(row, loop_length, pos_, square_width_, allow_tails);
	if (square.kind == SquareKind::HEAD || square.kind == SquareKind::BLURRED || square.kind == SquareKind::TAIL) {
		return refuse(Error::UNSPECIFIED); // an occupied square takes no note
	}
	// Room first, at the note's place: a refused place changes nothing
	if (!row.write_notes().reserve_for_key(pos_).has_value()) {
		return refuse(Error::INSUFFICIENT_RAM);
	}
	Inverse inverse = SetRowNotes::for_run(ctx, *target);
	// The copies on the other screens rebuild the array: the notes before, to put back if that fails
	NoteVector before;
	if (clip->wrapEditing) {
		try {
			before = row.notes();
		} catch (deluge::exception&) {
			return refuse(Error::INSUFFICIENT_RAM);
		}
	}
	const auto* instrument = static_cast<const Instrument*>(clip->output);
	const uint8_t velocity = velocity_.value_or(instrument->defaultVelocity);
	const int32_t wrap = static_cast<int32_t>(clip->getWrapEditLevel());
	if (square.kind == SquareKind::TAIL_CUT) {
		// A row with no tails: the note before ends where this one starts
		Note* cut = row.write_notes().try_get(row.notes().first_at_or_after(square.first));
		if (cut != nullptr && cut->pos == square.first) {
			cut->length = cut->length - (square.note_end - pos_);
		}
	}
	const int32_t i = row.write_notes().insert_sorted(pos_).value_or(-1);
	if (i == -1) {
		return refuse(Error::INSUFFICIENT_RAM); // reserved: never
	}
	Note& note = row.write_notes()[i];
	note.velocity = static_cast<uint8_t>(velocity);
	note.lift = static_cast<uint8_t>(kDefaultLiftValue);
	note.probability = static_cast<uint8_t>(row.getDefaultProbability());
	note.iterance = row.getDefaultIterance();
	note.fill = static_cast<uint8_t>(row.getDefaultFill(stack));
	const int32_t gap = i + 1 < std::ssize(row.notes()) ? row.notes()[i + 1].pos - note.pos
	                                                    : row.write_notes()[0].pos + loop_length - note.pos;
	note.length = std::min(length_, gap);
	if (clip->wrapEditing) {
		if (row.addCorrespondingNotes(pos_, length_, velocity, stack, allow_tails) != Error::NONE) {
			row.write_notes().swap(before);
			return refuse(Error::INSUFFICIENT_RAM);
		}
	}
	// The MPE under the new note cleared, once nothing can refuse: the region to the next note is the same with the
	// note and its copies in (the next note is looked for after the place)
	row.clearMPEUpUntilNextNote(stack, pos_, wrap);
	// The array may have been rebuilt: the note again, by its place
	Note* placed = row.write_notes().try_get(row.notes().first_at_or_after(pos_));
	if (placed != nullptr && placed->pos == pos_) {
		placed_ = PlacedNoteValues{.row = *address,
		                           .pos = placed->pos,
		                           .length = placed->length,
		                           .velocity = static_cast<uint8_t>(placed->velocity),
		                           .probability = static_cast<uint8_t>(placed->probability),
		                           .iterance = placed->iterance,
		                           .fill = static_cast<uint8_t>(placed->fill)};
	}
	runtime::note_placed(ctx.song, *clip, row, pos_);
	return inverse;
}

std::expected<Inverse, Error> RemoveNotes::apply(Context& ctx) {
	const std::optional<bridge::RowTarget> target = bridge::row_target(ctx.song, notes_.row);
	if (!target) {
		return std::unexpected(Error::BUG);
	}
	alignas(ModelStackWithNoteRow) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithNoteRow* stack = bridge::row_stack_of(memory, ctx.song, *target->clip, *target->row);
	if (stack == nullptr) {
		return std::unexpected(Error::BUG);
	}
	Inverse inverse = SetRowNotes::for_run(ctx, *target);
	const auto wrap = target->clip->getWrapEditLevel();
	const auto start = static_cast<int32_t>(notes_.pos);
	const int32_t width = notes_.length > 0 ? static_cast<int32_t>(notes_.length) : 1; // a single note: its start
	target->row->clearArea(start, width, stack, wrap);
	target->row->clearMPEUpUntilNextNote(stack, start, static_cast<int32_t>(wrap), true);
	return inverse;
}

uint64_t RemoveNotes::merge_scope() const noexcept {
	return row_scope(notes_.row);
}

std::expected<Inverse, Error> SetNoteLength::apply(Context& ctx) {
	const std::optional<bridge::RowTarget> target = bridge::row_target(ctx.song, row_);
	if (!target) {
		return std::unexpected(Error::BUG);
	}
	alignas(ModelStackWithNoteRow) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithNoteRow* stack = bridge::row_stack_of(memory, ctx.song, *target->clip, *target->row);
	NoteRow& row = *target->row;
	Note* note = stack != nullptr ? row.write_notes().try_get(row.notes().first_at_or_after(pos_)) : nullptr;
	if (note == nullptr || note->pos != pos_) {
		return std::unexpected(Error::BUG);
	}
	const int32_t old_length = note->length;
	Inverse inverse = SetRowNotes::for_run(ctx, *target);
	int32_t new_length = length_;
	int32_t area_start = 0;
	int32_t area_width = 0;
	const bool longer = new_length > old_length;
	if (longer) {
		new_length = std::min(new_length, row.getDistanceToNextNote(pos_, stack)); // not into the next note
		area_start = pos_;
		area_width = new_length;
	}
	else {
		area_start = pos_ + new_length;
		area_width = old_length - new_length;
	}
	row.clearArea(area_start, area_width, stack, target->clip->getWrapEditLevel(), longer);
	length_set_ = new_length;
	return inverse;
}

uint64_t SetNoteLength::merge_scope() const noexcept {
	return row_scope(row_);
}

} // namespace deluge::edits
