#include "model/edits/row_state.h"

#include "base/error.h"
#include "definitions_cxx.hpp"
#include "model/clip/instrument_clip.h"
#include "model/edits/edit.h"
#include "model/edits/reversible_edit.h"
#include "model/edits/row_notes.h"
#include "model/model_stack.h"
#include "model/note/note_row.h"
#include "model/note/note_vector.h"
#include "model/output.h"
#include "model/project_bridge/row_stack.h"
#include "model/project_bridge/row_target.h"
#include "model/song/song.h"
#include "model/topology/track_table.h"
#include "project/iterance.h"
#include "project/note_address.h"
#include "util/exceptions.h"

#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <utility>

namespace deluge::edits {

Inverse SetRowState::of(const bridge::RowTarget& target) {
	NoteVector notes;
	try {
		notes = target.row->notes;
	} catch (deluge::exception&) {
		return Inverse{};
	}
	const NoteRow& row = *target.row;
	return make_inverse<SetRowState>(target.address, target.y, true, row.probabilityValue, row.iteranceValue,
	                                 row.fillValue, row.sequenceDirectionMode(), std::move(notes));
}

Inverse SetRowState::absent(project::NoteRowAddress row, int32_t y) {
	return make_inverse<SetRowState>(row, y, false, 0, project::Iterance{}, 0, SequenceDirection::FORWARD,
	                                 NoteVector{});
}

std::expected<Inverse, Error> SetRowState::apply(Context& ctx) {
	::InstrumentClip* clip = bridge::instrument_clip_at(ctx.song, row_.clip);
	if (clip == nullptr) {
		return std::unexpected(Error::BUG);
	}
	if (!exists_) {
		// The row an edit made goes: the state before it had no row there
		int32_t place = 0;
		NoteRow* row = clip->find_row(row_.row, &place);
		if (row == nullptr) {
			return std::unexpected(Error::BUG);
		}
		// Its state goes to the inverse, its notes moved: an undo or redo never needs room for them
		NoteVector notes;
		notes.swap(row->notes);
		Inverse inverse = make_inverse<SetRowState>(row_, row->y(), true, row->probabilityValue, row->iteranceValue,
		                                            row->fillValue, row->sequenceDirectionMode(), std::move(notes));
		if (!inverse) {
			row->notes.swap(notes); // no room for the inverse: the row stays as it was
			return std::unexpected(Error::INSUFFICIENT_RAM);
		}
		{
			model::RecordOperation operation{ctx.song};
			(void)clip->detachNoteRowAtIndex(place);
		}
		clip->expectEvent();
		return inverse;
	}
	const bool kit = clip->output != nullptr && clip->output->type == OutputType::KIT;
	const bool was_there = bridge::row_target(ctx.song, row_).has_value();
	std::optional<bridge::RowTarget> target = row_or_remade(ctx, row_, y_, kit);
	if (!target) {
		return std::unexpected(Error::BUG);
	}
	NoteRow& row = *target->row;
	// The row's state goes to the inverse, its notes moved and these moved in: an undo or redo never needs room
	NoteVector before;
	before.swap(row.notes);
	Inverse inverse = was_there
	                      ? make_inverse<SetRowState>(row_, target->y, true, row.probabilityValue, row.iteranceValue,
	                                                  row.fillValue, row.sequenceDirectionMode(), std::move(before))
	                      : absent(row_, y_);
	row.notes.swap(notes_);
	row.probabilityValue = probability_;
	row.iteranceValue = iterance_;
	row.fillValue = fill_;
	if (row.sequenceDirectionMode() != direction_) {
		alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
		if (ModelStackWithNoteRow* stack = bridge::row_stack_of(memory, ctx.song, *target->clip, row)) {
			row.setSequenceDirectionMode(stack, direction_);
		}
	}
	target->clip->expectEvent();
	return inverse;
}

std::size_t SetRowState::memory_bytes() const noexcept {
	return sizeof(*this) + notes_.capacity() * sizeof(Note);
}

} // namespace deluge::edits
