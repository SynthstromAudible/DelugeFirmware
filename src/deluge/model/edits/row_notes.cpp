/*
 * Copyright © 2026 Synthstrom Audible Limited
 *
 * This file is part of The Synthstrom Audible Deluge Firmware.
 *
 * The Synthstrom Audible Deluge Firmware is free software: you can redistribute it and/or modify it under the
 * terms of the GNU General Public License as published by the Free Software Foundation,
 * either version 3 of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY;
 * without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along with this program.
 * If not, see <https://www.gnu.org/licenses/>.
 */

#include "model/edits/row_notes.h"

#include "model/action/action.h"
#include "model/clip/instrument_clip.h"
#include "model/model_stack.h"
#include "model/note/note_row.h"
#include "model/output.h"
#include "model/project_bridge/row_stack.h"
#include "model/project_bridge/row_target.h"
#include "model/song/song.h"
#include "model/topology/track_table.h"
#include "util/exceptions.h"

#include <utility>

namespace deluge::edits {

uint64_t row_scope(project::NoteRowAddress address, uint32_t run_tag) noexcept {
	const uint64_t row =
	    (static_cast<uint64_t>(std::to_underlying(address.clip)) << 32) | std::to_underlying(address.row);
	return run_tag == 0 ? row : (row * 0x9E3779B97F4A7C15ULL) ^ run_tag;
}

Inverse SetRowNotes::for_run(Context& ctx, const bridge::RowTarget& target, bool with_length,
                             std::optional<int32_t> run_offset, uint32_t run_tag) {
	if (ctx.step != nullptr
	    && run_in_step(*ctx.step, MergeKey::ROW_NOTES, row_scope(target.address, run_tag)) != nullptr) {
		const bool kit = target.clip->output != nullptr && target.clip->output->type == OutputType::KIT;
		return make_inverse<SetRowNotes>(target.address, target.y, kit, NoteVector{}, std::nullopt, run_offset,
		                                 run_tag);
	}
	return of(target, with_length, run_offset, run_tag);
}

Inverse SetRowNotes::of(const bridge::RowTarget& target, bool with_length, std::optional<int32_t> run_offset,
                        uint32_t run_tag) {
	NoteVector notes;
	try {
		notes = target.row->notes;
	} catch (deluge::exception&) {
		return Inverse{}; // no room for the snapshot
	}
	const bool kit = target.clip->output != nullptr && target.clip->output->type == OutputType::KIT;
	std::optional<int32_t> length;
	if (with_length) {
		alignas(ModelStackWithNoteRow) char memory[MODEL_STACK_MAX_SIZE];
		ModelStackWithNoteRow* stack = bridge::row_stack_of(memory, *currentSong, *target.clip, *target.row);
		length = stack != nullptr ? std::optional{stack->getLoopLength()} : std::nullopt;
	}
	return make_inverse<SetRowNotes>(target.address, target.y, kit, std::move(notes), length, run_offset, run_tag);
}

SetRowNotes::SetRowNotes(project::NoteRowAddress address, int32_t y, bool kit, NoteVector&& notes,
                         std::optional<int32_t> length, std::optional<int32_t> run_offset, uint32_t run_tag)
    : address_(address), y_(y), kit_(kit), notes_(std::move(notes)), length_(length), run_offset_(run_offset),
      run_tag_(run_tag) {
}

std::expected<Inverse, Error> SetRowNotes::apply(Context& ctx) {
	::InstrumentClip* clip = bridge::instrument_clip_at(ctx.song, address_.clip);
	if (clip == nullptr) {
		return std::unexpected(Error::BUG);
	}
	std::optional<bridge::RowTarget> target = bridge::row_target(ctx.song, address_);
	if (!target) {
		if (kit_) {
			return std::unexpected(Error::BUG);
		}
		{
			// A row made is a structural write: the records and the render's table take it at once
			model::RecordOperation operation{ctx.song};
			if (clip->make_row_at(y_, address_.row) == nullptr) {
				return std::unexpected(Error::BUG); // another row holds its y: never two rows at one
			}
		}
		target = bridge::row_target(ctx.song, address_);
		if (!target) {
			return std::unexpected(Error::BUG);
		}
	}
	// The row's notes now go to the inverse and these into the row: moved, so an undo never needs room
	NoteVector before;
	before.swap(target->row->notes);
	target->row->notes.swap(notes_);
	std::optional<int32_t> length_before;
	if (length_) {
		alignas(ModelStackWithNoteRow) char memory[MODEL_STACK_MAX_SIZE];
		ModelStackWithNoteRow* stack = bridge::row_stack_of(memory, ctx.song, *target->clip, *target->row);
		if (stack != nullptr) {
			length_before = stack->getLoopLength();
			NoteRecordsByEdit quiet;
			target->row->setLength(stack, *length_, nullptr, stack->getLastProcessedPos(),
			                       target->row->hasIndependentPlayPos());
		}
	}
	target->clip->expectEvent();
	std::optional<int32_t> undone_offset;
	if (run_offset_) {
		undone_offset = -*run_offset_;
	}
	return make_inverse<SetRowNotes>(address_, target->y, kit_, std::move(before), length_before, undone_offset,
	                                 run_tag_);
}

std::size_t SetRowNotes::memory_bytes() const noexcept {
	return sizeof(*this) + notes_.capacity() * sizeof(Note);
}

uint64_t SetRowNotes::merge_scope() const noexcept {
	return row_scope(address_, run_tag_);
}

bool SetRowNotes::absorb(ReversibleEdit& newer) {
	if (run_offset_) {
		const std::optional<int32_t> more = static_cast<SetRowNotes&>(newer).run_offset();
		*run_offset_ += more.value_or(0);
	}
	return true; // the oldest notes are the ones undo restores
}

} // namespace deluge::edits
