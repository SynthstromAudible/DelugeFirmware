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

#include "base/error.h"
#include "definitions_cxx.hpp"
#include "model/action/action.h"
#include "model/clip/instrument_clip.h"
#include "model/edits/edit.h"
#include "model/edits/lane_records.h"
#include "model/edits/reversible_edit.h"
#include "model/model_stack.h"
#include "model/note/note_row.h"
#include "model/output.h"
#include "model/project_bridge/row_stack.h"
#include "model/project_bridge/row_target.h"
#include "model/song/song.h"
#include "model/topology/track_table.h"
#include "project/clip_address.h"
#include "project/note_address.h"
#include "project/topology/ids.h"
#include "util/exceptions.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace deluge::edits {

uint64_t row_scope(project::NoteRowAddress address, uint32_t run_tag) noexcept {
	const uint64_t row =
	    (static_cast<uint64_t>(std::to_underlying(address.clip)) << 32) | std::to_underlying(address.row);
	return run_tag == 0 ? row : (row * 0x9E3779B97F4A7C15ULL) ^ run_tag;
}

Inverse SetRowNotes::for_run(Context& ctx, const bridge::RowTarget& target, bool with_length, uint32_t run_tag) {
	if (ctx.step != nullptr
	    && run_in_step(*ctx.step, MergeKey::ROW_NOTES, row_scope(target.address, run_tag)) != nullptr) {
		const bool kit = target.clip->output != nullptr && target.clip->output->type == OutputType::KIT;
		return make_inverse<SetRowNotes>(target.address, target.y, kit, NoteVector{}, std::nullopt, run_tag);
	}
	return of(target, with_length, run_tag);
}

Inverse SetRowNotes::of(const bridge::RowTarget& target, bool with_length, uint32_t run_tag) {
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
	return make_inverse<SetRowNotes>(target.address, target.y, kit, std::move(notes), length, run_tag);
}

SetRowNotes::SetRowNotes(project::NoteRowAddress address, int32_t y, bool kit, NoteVector&& notes,
                         std::optional<int32_t> length, uint32_t run_tag)
    : address_(address), y_(y), kit_(kit), notes_(std::move(notes)), length_(length), run_tag_(run_tag) {
}

std::optional<bridge::RowTarget> row_or_remade(Context& ctx, project::NoteRowAddress address, int32_t y, bool kit) {
	::InstrumentClip* clip = bridge::instrument_clip_at(ctx.song, address.clip);
	if (clip == nullptr) {
		return std::nullopt;
	}
	if (std::optional<bridge::RowTarget> target = bridge::row_target(ctx.song, address)) {
		return target;
	}
	if (kit) {
		return std::nullopt;
	}
	{
		// A row made is a structural write: the records and the render's table take it at once
		model::RecordOperation operation{ctx.song};
		if (clip->make_row_at(y, address.row) == nullptr) {
			return std::nullopt; // another row holds its y: never two rows at one
		}
	}
	return bridge::row_target(ctx.song, address);
}

std::expected<Inverse, Error> SetRowNotes::apply(Context& ctx) {
	std::optional<bridge::RowTarget> target = row_or_remade(ctx, address_, y_, kit_);
	if (!target) {
		return std::unexpected(Error::BUG);
	}
	// The row's notes now go to the inverse and these into the row: moved, so an undo never needs room
	NoteVector before;
	before.swap(target->row->notes);
	target->row->notes.swap(notes_);
	std::optional<int32_t> length_before;
	std::optional<RecordedLanes> lanes = std::exchange(lanes_, std::nullopt);
	bool lanes_run = false;
	if (length_) {
		alignas(ModelStackWithNoteRow) char memory[MODEL_STACK_MAX_SIZE];
		ModelStackWithNoteRow* stack = bridge::row_stack_of(memory, ctx.song, *target->clip, *target->row);
		if (stack != nullptr) {
			length_before = stack->getLoopLength();
			// A shortening's lanes first, so the length's own trim finds nothing past the end
			if (lanes && *length_ < *length_before) {
				if (!lanes->run(ctx)) {
					return std::unexpected(Error::BUG);
				}
				lanes_run = true;
			}
			target->row->setLength(stack, *length_, stack->getLastProcessedPos(), target->row->hasIndependentPlayPos());
		}
	}
	if (lanes && !lanes_run && !lanes->run(ctx)) {
		return std::unexpected(Error::BUG);
	}
	target->clip->expectEvent();
	Inverse inverse = make_inverse<SetRowNotes>(address_, target->y, kit_, std::move(before), length_before, run_tag_);
	if (inverse && lanes) {
		static_cast<SetRowNotes&>(*inverse).hold_lanes(std::move(*lanes));
	}
	return inverse;
}

std::size_t SetRowNotes::memory_bytes() const noexcept {
	return sizeof(*this) + notes_.capacity() * sizeof(Note) + (lanes_ ? lanes_->held_bytes() : 0);
}

bool SetRowNotes::absorb(ReversibleEdit& newer) {
	auto& later = static_cast<SetRowNotes&>(newer);
	if (later.lanes_) {
		if (lanes_) {
			lanes_->absorb_newer(std::move(*later.lanes_));
		}
		else {
			lanes_ = std::move(later.lanes_);
		}
	}
	return true;
}

Inverse SetRowsNotes::of(::InstrumentClip& clip, std::span<const project::NoteRowId> ids) {
	const bool kit = clip.output != nullptr && clip.output->type == OutputType::KIT;
	std::vector<Row> rows;
	try {
		for (const project::NoteRowId id : ids) {
			if (std::ranges::contains(rows, id, &Row::id)) {
				continue; // a row both a source and a destination: once
			}
			int32_t place = 0;
			if (NoteRow* row = clip.find_row(id, &place)) {
				rows.push_back(Row{.id = id, .y = clip.getNoteRowId(row, place), .kit = kit, .notes = row->notes});
			}
		}
	} catch (deluge::exception&) {
		return Inverse{};
	}
	return make_inverse<SetRowsNotes>(project::ClipAddress{clip.id()}, std::move(rows));
}

Inverse SetRowsNotes::of_all(::InstrumentClip& clip) {
	std::vector<project::NoteRowId> ids;
	for (NoteRow& row : clip.noteRows) {
		if (const std::optional<project::NoteRowId> id = row.row_id()) {
			ids.push_back(*id);
		}
	}
	return of(clip, ids);
}

std::expected<Inverse, Error> SetRowsNotes::apply(Context& ctx) {
	std::expected<Inverse, Error> inverse = set_rows(ctx);
	if (!inverse || !lanes_) {
		return inverse;
	}
	RecordedLanes lanes = std::move(*std::exchange(lanes_, std::nullopt));
	if (!lanes.run(ctx)) {
		return std::unexpected(Error::BUG);
	}
	if (*inverse) {
		static_cast<SetRowsNotes&>(**inverse).hold_lanes(std::move(lanes));
	}
	return inverse;
}

bool SetRowsNotes::absorb(ReversibleEdit& newer) {
	auto& later = static_cast<SetRowsNotes&>(newer);
	if (later.lanes_) {
		if (lanes_) {
			lanes_->absorb_newer(std::move(*later.lanes_));
		}
		else {
			lanes_ = std::move(later.lanes_);
		}
	}
	return true;
}

std::expected<Inverse, Error> SetRowsNotes::set_rows(Context& ctx) {
	if (rows_.empty()) {
		return make_inverse<SetRowsNotes>(clip_);
	}
	// Every row first, before any is made: a gone kit row, or a gone row whose y is held, refuses with nothing changed
	::InstrumentClip* clip = bridge::instrument_clip_at(ctx.song, project::ClipId{clip_.clip_id});
	if (clip == nullptr) {
		return std::unexpected(Error::BUG);
	}
	for (const Row& row : rows_) {
		if (bridge::row_target(ctx.song,
		                       project::NoteRowAddress{.clip = project::ClipId{clip_.clip_id}, .row = row.id})) {
			continue;
		}
		const bool y_taken = clip->getNoteRowForYNote(row.y) != nullptr
		                     || std::ranges::count(rows_, row.y, &Row::y) > 1; // two gone rows made at one y
		if (row.kit || y_taken) {
			return std::unexpected(Error::BUG);
		}
	}
	std::vector<bridge::RowTarget> targets;
	targets.reserve(rows_.size());
	for (const Row& row : rows_) {
		std::optional<bridge::RowTarget> target = row_or_remade(
		    ctx, project::NoteRowAddress{.clip = project::ClipId{clip_.clip_id}, .row = row.id}, row.y, row.kit);
		if (!target) {
			return std::unexpected(Error::BUG);
		}
		targets.push_back(*target);
	}
	// A remade row may have moved the others: resolve again once all are had
	std::vector<Row> before;
	before.reserve(rows_.size());
	for (Row& row : rows_) {
		std::optional<bridge::RowTarget> target = bridge::row_target(
		    ctx.song, project::NoteRowAddress{.clip = project::ClipId{clip_.clip_id}, .row = row.id});
		if (!target) {
			return std::unexpected(Error::BUG);
		}
		Row was{.id = row.id, .y = target->y, .kit = row.kit, .notes = {}};
		was.notes.swap(target->row->notes);
		target->row->notes.swap(row.notes);
		before.push_back(std::move(was));
		target->clip->expectEvent();
	}
	return make_inverse<SetRowsNotes>(clip_, std::move(before));
}

std::size_t SetRowsNotes::memory_bytes() const noexcept {
	std::size_t bytes = sizeof(*this) + rows_.capacity() * sizeof(Row);
	for (const Row& row : rows_) {
		bytes += row.notes.capacity() * sizeof(Note);
	}
	return bytes + (lanes_ ? lanes_->held_bytes() : 0);
}

uint64_t SetRowNotes::merge_scope() const noexcept {
	return row_scope(address_, run_tag_);
}

} // namespace deluge::edits
