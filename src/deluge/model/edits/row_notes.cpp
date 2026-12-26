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
#include "model/edits/record_states.h"
#include "model/edits/reversible_edit.h"
#include "model/model_stack.h"
#include "model/note/note_row.h"
#include "model/note/note_vector.h"
#include "model/output.h"
#include "model/project_bridge/row_stack.h"
#include "model/project_bridge/row_target.h"
#include "model/song/song.h"
#include "model/topology/track_table.h"
#include "project/capture_stores.h"
#include "project/clip_address.h"
#include "project/doc_note_row.h"
#include "project/note_address.h"
#include "project/shared.h"
#include "project/topology/ids.h"
#include "util/exceptions.h"

import std.compat;

namespace deluge::edits {

uint64_t row_scope(project::NoteRowAddress address, uint32_t run_tag) noexcept {
	const uint64_t row =
	    (static_cast<uint64_t>(std::to_underlying(address.clip)) << 32) | std::to_underlying(address.row);
	return run_tag == 0 ? row : (row * 0x9E3779B97F4A7C15ULL) ^ run_tag;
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

namespace {

/// @brief Says, in @p ctx's pre-check, that the revert leaves row @p address holding @p notes: the row as the step's
///        newer records leave it, or as it is, with these notes. A gone row (made again by the revert) says nothing,
///        and the step's older pairs judge it as it is.
void leaves_notes(const Context& ctx, project::NoteRowAddress address, const NoteVector& notes) {
	if (ctx.record_states == nullptr) {
		return;
	}
	const project::Shared<project::DocNoteRow>* held = ctx.record_states->find<project::NoteRowRecords>(address);
	const project::Shared<project::DocNoteRow> row =
	    held != nullptr ? *held : project::NoteRowRecords::live(ctx.model, address);
	if (!row) {
		return;
	}
	project::DocNoteRow left = *row;
	left.notes = notes;
	ctx.record_states->set<project::NoteRowRecords>(address,
	                                                project::Shared<project::DocNoteRow>::make(std::move(left)));
}

} // namespace

Error SetRowsNotes::refusal(Context& ctx) const {
	for (const Row& row : rows_) {
		leaves_notes(ctx, project::NoteRowAddress{.clip = project::ClipId{clip_.clip_id}, .row = row.id}, row.notes);
	}
	return Error::NONE;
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
				rows.push_back(Row{.id = id, .y = clip.getNoteRowId(row, place), .kit = kit, .notes = row->notes()});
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
	return set_rows(ctx);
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
		was.notes.swap(target->row->write_notes());
		target->row->write_notes().swap(row.notes);
		before.push_back(std::move(was));
		target->clip->expectEvent();
	}
	return make_inverse<SetRowsNotes>(clip_, std::move(before));
}

std::size_t SetRowsNotes::memory_bytes() const noexcept {
	std::size_t bytes = sizeof(*this) + rows_.capacity() * sizeof(Row);
	for (const Row& row : rows_) {
		bytes += row.notes.memory_bytes();
	}
	return bytes;
}

} // namespace deluge::edits
