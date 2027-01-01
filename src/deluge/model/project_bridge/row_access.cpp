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
#include "model/project_bridge/row_access.h"

#include "definitions_cxx.hpp"
#include "model/clip/instrument_clip.h"
#include "model/drum/drum.h"
#include "model/edits/kit_row_edits.h"
#include "model/instrument/kit.h"
#include "model/note/note_row.h"
#include "model/output.h"
#include "model/project_bridge/param_stack.h"
#include "model/project_bridge/param_tree.h"
#include "model/project_bridge/row_stack.h"
#include "model/song/song.h"
#include "model/topology/track_table.h"
#include "project/doc_clip.h"
#include "project/doc_note_row.h"
#include "project/note_address.h"
#include "project/owner_key.h"
#include "project/param_address.h"
#include "project/param_automation.h"
#include "project/row_access.h"
#include "project/song.h"
#include "project/topology/ids.h"

import std.compat;
import deluge.project.row_order;

namespace deluge::bridge {

namespace {

::InstrumentClip* clip_of(void* context, project::ClipId id) {
	return instrument_clip_at(*static_cast<::Song*>(context), id);
}

/// @return Whether @p clip is a kit's: its rows are ordered as the user gave them, not by pitch.
bool is_kit_clip(const ::InstrumentClip& clip) {
	return clip.output != nullptr && clip.output->type == OutputType::KIT;
}

/// @brief @p row, a kit row a restore made again playing its drum, takes back the expression lanes the model kept for
///        it under its drum and @p clip (a removed row's set goes with it, its lanes staying): a set of its own, bound
///        to them. Nothing where the model keeps none.
void take_kept_expression(::Song& song, ::InstrumentClip& clip, NoteRow& row) {
	const std::optional<ParamOwnerKey> key = row.drum != nullptr ? tree_key_for(row.drum, &clip) : std::nullopt;
	const project::DocParamManager* kept = key ? read_tree_slot(song.project, *key) : nullptr;
	const std::optional<uint32_t> drum = row.drum != nullptr ? row.drum->id() : std::nullopt;
	if (kept == nullptr || !kept->expression || !drum) {
		return;
	}
	// The set made again plays the kept lanes, its automation flags read from them, as a load binds it
	follow_expression_set(song, project::OwnerKey{.owner = project::OwnerId::drum(*drum), .clip_id = clip.id()});
}

} // namespace

void clear_kept_expression(::Song& song, ::InstrumentClip& clip, project::KitRowId kit_row, const NoteRow* taker) {
	if (std::ranges::any_of(clip.noteRows,
	                        [&](const NoteRow& row) { return &row != taker && row.doc_kit_row() == kit_row; })) {
		return; // another row plays the drum: the slot's lanes are its
	}
	Drum* const drum = clip.output != nullptr && clip.output->type == OutputType::KIT
	                       ? static_cast<::Kit&>(*clip.output).drumWithId(std::to_underlying(kit_row))
	                       : nullptr;
	const std::optional<ParamOwnerKey> key = drum != nullptr ? tree_key_for(drum, &clip) : std::nullopt;
	const project::DocParamManager* kept = key ? read_tree_slot(song.project, *key) : nullptr;
	if (kept == nullptr || !kept->expression) {
		return;
	}
	if (project::DocParamManager* slot = find_tree_slot(song.project, *key)) {
		slot->expression.reset();
	}
}

namespace {

bool orders_by_pitch(const project::Song& /*song*/, project::ClipId id, void* context) {
	const ::InstrumentClip* clip = clip_of(context, id);
	return clip == nullptr || !is_kit_clip(*clip);
}

project::DocNoteRow* make(project::Song& /*song*/, const project::NoteRowAddress& address,
                          const project::DocNoteRow& version, void* context) {
	::InstrumentClip* clip = clip_of(context, address.clip);
	if (clip == nullptr) {
		return nullptr;
	}
	if (is_kit_clip(*clip)) {
		// At the clip's end, its order (restored after the rows) putting it in its place, playing its drum at once. The
		// restore's operation holds the render around the row's unheld one: the last render lane drops that hold
		auto& song = *static_cast<::Song*>(context);
		NoteRow* row = edits::writes::make_kit_clip_row(song, *clip, static_cast<int32_t>(std::ssize(clip->noteRows)),
		                                                address.row, version.kit_row);
		if (row == nullptr) {
			return nullptr;
		}
		take_kept_expression(song, *clip, *row);
		return clip->docClip_ != nullptr ? clip->docClip_->find_row(address.row) : nullptr;
	}
	NoteRow* row = nullptr;
	{
		// A row made is a structural write: the records and the render's table take it at once
		model::RecordOperation operation{*static_cast<::Song*>(context)};
		row = clip->make_row_at(version.y, address.row);
	}
	if (row == nullptr) {
		return nullptr;
	}
	clip->expectEvent();
	return clip->docClip_ != nullptr ? clip->docClip_->find_row(address.row) : nullptr;
}

bool drop(project::Song& /*song*/, const project::NoteRowAddress& address, void* context) {
	::InstrumentClip* clip = clip_of(context, address.clip);
	int32_t place = 0;
	if (clip == nullptr || clip->find_row(address.row, &place) == nullptr) {
		return false;
	}
	if (is_kit_clip(*clip)) {
		edits::writes::take_kit_clip_row(*static_cast<::Song*>(context), *clip, place);
		return true;
	}
	{
		model::RecordOperation operation{*static_cast<::Song*>(context)};
		(void)clip->detachNoteRowAtIndex(place);
	}
	clip->expectEvent();
	return true;
}

std::optional<project::RowOrder> order(const project::Song& /*song*/, project::ClipId id, void* context) {
	const ::InstrumentClip* clip = clip_of(context, id);
	if (clip == nullptr || !is_kit_clip(*clip)) {
		return std::nullopt;
	}
	project::RowOrder order;
	order.rows.reserve(static_cast<std::size_t>(std::ssize(clip->noteRows)));
	for (const NoteRow& row : clip->noteRows) {
		if (const std::optional<project::NoteRowId> row_id = row.row_id()) {
			order.rows.push_back(*row_id);
		}
	}
	return order;
}

void reorder(project::Song& /*song*/, project::ClipId id, const project::RowOrder& order, void* context) {
	::InstrumentClip* clip = clip_of(context, id);
	if (clip == nullptr || !is_kit_clip(*clip)) {
		return;
	}
	// Each row the order names moves up into its place, one neighbour at a time, as a gesture's move does
	model::RecordOperation operation{*static_cast<::Song*>(context)};
	int32_t placed = 0;
	for (const project::NoteRowId wanted : order.rows) {
		int32_t at = placed;
		while (at < std::ssize(clip->noteRows) && clip->noteRows[at].row_id() != wanted) {
			at++;
		}
		if (at == std::ssize(clip->noteRows)) {
			continue; // a row the clip no longer holds
		}
		for (; at > placed; at--) {
			clip->noteRows.swapRows(at - 1, at);
		}
		placed++;
	}
	// A kit row's place is no record's: the clip's rows are handed over again in their new order
	static_cast<::Song*>(context)->live.rows.mark(id, std::nullopt);
}

} // namespace

void install_row_access(::Song& song) {
	song.project.set_row_access({.orders_by_pitch = &orders_by_pitch,
	                             .make = &make,
	                             .drop = &drop,
	                             .order = &order,
	                             .reorder = &reorder,
	                             .context = &song});
}

} // namespace deluge::bridge
