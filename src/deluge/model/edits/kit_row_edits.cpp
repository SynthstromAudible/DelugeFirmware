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

#include "model/edits/kit_row_edits.h"
#include "base/error.h"
#include "definitions_cxx.hpp"
#include "libdeluge/system.h"
#include "model/clip/clip_array.h"
#include "model/edits/edit.h"
#include "model/edits/reversible_edit.h"
#include "model/edits/write_recorder.h"
#include "project/arp_record.h"
#include "project/lane_write_scope.h"

#include "model/clip/instrument_clip.h"
#include "model/drum/drum.h"
#include "model/instrument/kit.h"
#include "model/instrument/kit_reconciler.h"
#include "model/model_stack.h"
#include "model/note/note_row.h"
#include "model/project_bridge/arp_bridge.h"
#include "model/project_bridge/row_access.h"
#include "model/project_bridge/row_stack.h"
#include "model/song/song.h"
#include "model/topology/track_table.h"
#include "project/capture_stores.h"
#include "project/doc_note_row.h"
#include "project/edit_guard.h"
#include "project/song.h"
#include "project/topology/ids.h"
#include "project/topology/topology.h"

import std.compat;

namespace deluge::edits::writes {

namespace {

/// The place of the row @p id in @p rows, or nullopt.
[[nodiscard]] std::optional<std::ptrdiff_t> place_of(const project::Kit& rows, project::KitRowId id) {
	const auto at = std::ranges::find(rows.rows, id, &project::KitRow::id);
	return at != rows.rows.end() ? std::optional{at - rows.rows.begin()} : std::nullopt;
}

/// @p at held to [0, @p size].
[[nodiscard]] std::ptrdiff_t clamped(int32_t at, std::size_t size) {
	return std::clamp<std::ptrdiff_t>(at, 0, static_cast<std::ptrdiff_t>(size));
}

} // namespace

std::expected<project::KitRowId, Error> add_kit_row(Context& ctx, ::Kit& kit, int32_t at, project::DocDrum drum,
                                                    std::optional<project::KitRowId> id) {
	model::RecordOperation operation{ctx.song};
	project::Kit* rows = model::kit_record(ctx.song, kit);
	if (rows == nullptr) {
		return std::unexpected(Error::BUG);
	}
	const project::KitRowId row = id ? *id : project::KitRowId{ctx.song.generateNewDrumId()};
	const project::DocDrum* held = ctx.model.drum_structure.find(std::to_underlying(row));
	if (held == nullptr) {
		*ctx.model.drum_structure.write(std::to_underlying(row),
		                                deluge::edits::sink<deluge::project::DrumRecords>(ctx.model)) = std::move(drum);
	}
	else if (!id) {
		return std::unexpected(Error::BUG); // a minted id another record holds
	}
	if (!place_of(*rows, row)) {
		rows->rows.insert(rows->rows.begin() + clamped(at, rows->rows.size()), project::KitRow{.id = row});
	}
	return row;
}

void remove_kit_row(Context& ctx, ::Kit& kit, project::KitRowId id) {
	model::RecordOperation operation{ctx.song};
	if (project::Kit* rows = model::kit_record(ctx.song, kit)) {
		std::erase_if(rows->rows, [&](const project::KitRow& row) { return row.id == id; });
	}
}

void move_kit_row(Context& ctx, ::Kit& kit, project::KitRowId id, int32_t to) {
	model::RecordOperation operation{ctx.song};
	project::Kit* rows = model::kit_record(ctx.song, kit);
	const std::optional<std::ptrdiff_t> from = rows != nullptr ? place_of(*rows, id) : std::nullopt;
	if (!from) {
		return;
	}
	const project::KitRow row = rows->rows[*from];
	rows->rows.erase(rows->rows.begin() + *from);
	rows->rows.insert(rows->rows.begin() + clamped(to, rows->rows.size()), row);
	model::kit_rows_reordered(ctx.song);
}

Error set_note_row_kit_row(Context& ctx, ::InstrumentClip& clip, project::NoteRowId row,
                           std::optional<project::KitRowId> kit_row) {
	// The render meets the link as published, the row's drum through its next take: its end's reconcile holds only
	// for the engine state it touches
	model::RecordOperation operation{ctx.song, model::RenderHold::None};
	for (NoteRow& note_row : clip.noteRows) {
		if (note_row.row_id() == row && note_row.docNoteRow_ != nullptr) {
			note_row.note_write(); // the link is the row's record: its step's pair undoes it
			note_row.docNoteRow_->kit_row = kit_row;
			return Error::NONE;
		}
	}
	return Error::BUG;
}

NoteRow* make_kit_clip_row(::Song& song, ::InstrumentClip& clip, int32_t at, project::NoteRowId id,
                           std::optional<project::KitRowId> kit_row) {
	return AddNoteRow::make_row(song, clip, at, id, kit_row);
}

void take_kit_clip_row(::Song& song, ::InstrumentClip& clip, int32_t index) {
	RemoveNoteRow::take_row(song, clip, index);
}

} // namespace deluge::edits::writes

namespace deluge::edits {

namespace {

/// The kit on the track @p track, or nullptr.
[[nodiscard]] ::Kit* kit_of(Context& ctx, project::TrackId track) {
	for (Output* output = ctx.song.live.media.first_output; output != nullptr; output = output->next) {
		if (output->type == OutputType::KIT && output->id() == std::to_underlying(track)) {
			return static_cast<::Kit*>(output);
		}
	}
	return nullptr;
}

/// The kit clip @p id names, or nullptr.
[[nodiscard]] ::InstrumentClip* kit_clip_of(Context& ctx, project::ClipId id) {
	for (ClipArray* clips : {&ctx.song.live.clips.session_clips, &ctx.song.live.clips.arrangement_only_clips}) {
		for (int32_t c = 0; c < std::ssize(*clips); c++) {
			Clip* clip = (*clips)[c];
			if (clip->id() == std::to_underlying(id) && clip->type == ClipType::INSTRUMENT && clip->output != nullptr
			    && clip->output->type == OutputType::KIT) {
				return static_cast<::InstrumentClip*>(clip);
			}
		}
	}
	return nullptr;
}

/// The place of the row @p id in @p clip, or nullopt.
[[nodiscard]] std::optional<int32_t> row_index(const ::InstrumentClip& clip, project::NoteRowId id) {
	for (int32_t i = 0; i < std::ssize(clip.noteRows); i++) {
		if (clip.noteRows[i].row_id() == id) {
			return i;
		}
	}
	return std::nullopt;
}

/// Whether a row of one of @p kit's clips plays the kit row @p id.
[[nodiscard]] bool any_row_plays(Context& ctx, const ::Kit& kit, project::KitRowId id) {
	for (ClipArray* clips : {&ctx.song.live.clips.session_clips, &ctx.song.live.clips.arrangement_only_clips}) {
		for (int32_t c = 0; c < std::ssize(*clips); c++) {
			Clip* clip = (*clips)[c];
			if (clip->output != &kit || clip->type != ClipType::INSTRUMENT) {
				continue;
			}
			for (const NoteRow& row : static_cast<::InstrumentClip*>(clip)->noteRows) {
				if (row.doc_kit_row() == id) {
					return true;
				}
			}
		}
	}
	return false;
}

} // namespace

std::expected<Inverse, Error> AddKitRow::apply(Context& ctx) {
	::Kit* kit = kit_of(ctx, kit_);
	if (kit == nullptr) {
		return std::unexpected(Error::BUG);
	}
	const project::KitRowId id = id_ ? *id_ : project::KitRowId{ctx.song.generateNewDrumId()};
	if (const auto added = writes::add_kit_row(ctx, *kit, at_, drum_, id); !added) {
		return std::unexpected(added.error());
	}
	id_ = id;
	return Inverse{};
}

std::size_t AddKitRow::memory_bytes() const noexcept {
	return sizeof(*this) + drum_.heap_bytes();
}

std::expected<Inverse, Error> RemoveKitRow::apply(Context& ctx) {
	::Kit* kit = kit_of(ctx, kit_);
	project::Kit* rows = kit != nullptr ? model::kit_record(ctx.song, *kit) : nullptr;
	const project::DocDrum* record = ctx.model.drum_structure.find(std::to_underlying(id_));
	const auto at =
	    rows != nullptr ? std::ranges::find(rows->rows, id_, &project::KitRow::id) : decltype(rows->rows.end()){};
	if (rows == nullptr || record == nullptr || at == rows->rows.end() || any_row_plays(ctx, *kit, id_)) {
		return std::unexpected(Error::BUG);
	}
	// What its arp generated as it played reaches its record, which stays with the hibernated drum
	if (const Drum* drum = kit->drumWithId(std::to_underlying(id_)); drum != nullptr && record->arp) {
		const project::LaneWriteScope scope{project::LaneWrite::Load}; // the record follows its drum
		ctx.model.drum_structure
		    .write(std::to_underlying(id_), deluge::edits::sink<deluge::project::DrumRecords>(ctx.model))
		    ->arp.write()
		    ->generated = bridge::generatedOf(drum->arpAsSaved());
	}
	writes::remove_kit_row(ctx, *kit, id_);
	return Inverse{};
}

std::expected<Inverse, Error> AdoptKitRowDrum::apply(Context& ctx) {
	::Kit* kit = kit_of(ctx, kit_);
	project::Kit* rows = kit != nullptr ? model::kit_record(ctx.song, *kit) : nullptr;
	if (rows == nullptr || drum_ == nullptr) {
		return std::unexpected(Error::BUG);
	}
	std::optional<std::ptrdiff_t> at;
	if (replaces_) {
		const auto found = std::ranges::find(rows->rows, *replaces_, &project::KitRow::id);
		if (found == rows->rows.end() || ctx.model.drum_structure.find(std::to_underlying(*replaces_)) == nullptr) {
			return std::unexpected(Error::BUG);
		}
		at = found - rows->rows.begin();
	}
	model::RecordOperation operation{ctx.song}; // the rows' drums follow once, at its end
	::Drum* const drum = std::exchange(drum_, nullptr);
	drum->setName(std::move(name_)); // held until adoption, which hands it to the drum's record
	kit->addDrum(drum, &ctx.song);   // its record and its row, at the kit's top
	if (!drum->id()) {
		return std::unexpected(Error::BUG);
	}
	id_ = project::KitRowId{*drum->id()};
	if (!at) {
		return Inverse{};
	}
	writes::move_kit_row(ctx, *kit, *id_, static_cast<int32_t>(*at));
	for (ClipArray* clips : {&ctx.song.live.clips.session_clips, &ctx.song.live.clips.arrangement_only_clips}) {
		for (int32_t c = 0; c < std::ssize(*clips); c++) {
			Clip* clip = (*clips)[c];
			if (clip->output != kit || clip->type != ClipType::INSTRUMENT) {
				continue;
			}
			auto& kit_clip = static_cast<::InstrumentClip&>(*clip);
			for (const NoteRow& row : kit_clip.noteRows) {
				if (row.doc_kit_row() == replaces_ && row.row_id()) {
					(void)writes::set_note_row_kit_row(ctx, kit_clip, *row.row_id(), id_);
				}
			}
		}
	}
	// What the replaced drum's arp generated as it played reaches its record, which stays with the hibernated drum
	if (const Drum* old = kit->drumWithId(std::to_underlying(*replaces_));
	    old != nullptr && ctx.model.drum_structure.find(std::to_underlying(*replaces_))->arp) {
		const project::LaneWriteScope scope{project::LaneWrite::Load}; // the record follows its drum
		ctx.model.drum_structure
		    .write(std::to_underlying(*replaces_), deluge::edits::sink<deluge::project::DrumRecords>(ctx.model))
		    ->arp.write()
		    ->generated = bridge::generatedOf(old->arpAsSaved());
	}
	writes::remove_kit_row(ctx, *kit, *replaces_);
	// The kit's rows, and its clips' rows' links, come back by the step's versions
	return Inverse{};
}

// Out of line: a caller in a unit tree that links no edits (the slice core) names the constructor, not the vtable
AddNoteRow::AddNoteRow(project::ClipId clip, int32_t at, std::optional<project::KitRowId> kit_row,
                       std::optional<project::NoteRowId> id, std::optional<int16_t> colour_offset)
    : clip_(clip), at_(at), kit_row_(kit_row), id_(id), colour_offset_(colour_offset) {
}

std::expected<Inverse, Error> AddNoteRow::apply(Context& ctx) {
	::InstrumentClip* clip = kit_clip_of(ctx, clip_);
	if (clip == nullptr) {
		return std::unexpected(Error::BUG);
	}
	const project::NoteRowId id = id_ ? *id_ : ctx.model.topology.mint_note_row();
	model::RecordOperation operation{ctx.song, model::RenderHold::None}; // the render meets the row as published
	NoteRow* row = writes::make_kit_clip_row(ctx.song, *clip, at_, id, kit_row_);
	if (row == nullptr) {
		return std::unexpected(Error::INSUFFICIENT_RAM); // nothing written: no step
	}
	if (kit_row_) {
		bridge::clear_kept_expression(ctx.song, *clip, *kit_row_, row); // the new row takes its drum's slot clean
	}
	clip->colour_new_row(*row, ctx.song); // keyed by the id, so a redo after a removal colours it the same
	if (colour_offset_) {
		clip->setColourOffset(*colour_offset_);
	}
	id_ = id;
	return Inverse{};
}

std::expected<Inverse, Error> RemoveNoteRow::apply(Context& ctx) {
	::InstrumentClip* clip = kit_clip_of(ctx, clip_);
	const std::optional<int32_t> index = clip != nullptr ? row_index(*clip, id_) : std::nullopt;
	if (!index || clip->noteRows[*index].docNoteRow_ == nullptr) {
		return std::unexpected(Error::BUG);
	}
	writes::take_kit_clip_row(ctx.song, *clip, *index);
	return Inverse{};
}

NoteRow* AddNoteRow::make_row(::Song& song, ::InstrumentClip& clip, int32_t at, project::NoteRowId id,
                              std::optional<project::KitRowId> kit_row) {
	song.project.note_row_order(project::ClipId{clip.id()}, recorder());
	// A kit clip's row list is one the render plays only as published (a take's source aside, whose edits hold)
	model::RecordOperation operation{song, model::RenderHold::None};
	NoteRow* row = clip.insertRowWithRoom(std::clamp<int32_t>(at, 0, static_cast<int32_t>(std::ssize(clip.noteRows))));
	if (row == nullptr) {
		return nullptr;
	}
	clip.bindNoteRowStructure(*row, id); // its record noted as made, under the id given
	auto& kit = static_cast<::Kit&>(*clip.output);
	Drum* drum = kit_row ? kit.drumWithId(std::to_underlying(*kit_row)) : nullptr;
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	row->setDrum(drum, &kit, bridge::row_stack_of(memory, song, clip, *row));
	clip.expectEvent();
	return row;
}

void RemoveNoteRow::take_row(::Song& song, ::InstrumentClip& clip, int32_t index) {
	song.project.note_row_order(project::ClipId{clip.id()}, recorder());
	model::RecordOperation operation{song, model::RenderHold::None}; // the render meets the row's going as published
	NoteRow& row = clip.noteRows[index];
	row.note_write(); // the record as it stands, its link too: the drum's release below clears the link
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithNoteRow* row_stack = bridge::row_stack_of(memory, song, clip, row);
	{
		// Its note ends now, on its drum, as a deletion's own stop ends it; the render plays nothing of the sets
		// parked below, until its take drops the row. Both write the row's player: held
		const AudioExcludedSection section;
		clip.player().stop_row(*row_stack, row);
		clip.player().drop_row_sets(row);
	}
	row.setDrum(nullptr, static_cast<::Kit*>(clip.output), row_stack); // its params to the backup, under its drum
	(void)clip.unbindNoteRowStructure(row);                            // its record erased
	clip.noteRows.deleteNoteRowAtIndex(index);
	static_cast<::Kit&>(*clip.output).rederive_arp_after_rows(clip); // a held note of the row's ends
	clip.expectEvent();
}

std::expected<Inverse, Error> MoveNoteRow::apply(Context& ctx) {
	::InstrumentClip* clip = kit_clip_of(ctx, clip_);
	const std::optional<int32_t> from = clip != nullptr ? row_index(*clip, id_) : std::nullopt;
	if (!from) {
		return std::unexpected(Error::BUG);
	}
	const int32_t to = std::clamp<int32_t>(to_, 0, static_cast<int32_t>(std::ssize(clip->noteRows)) - 1);
	ctx.model.note_row_order(clip_, recorder());
	// The render plays the list only as published, the swaps reaching it with the republish below; a take's source,
	// whose list it walks, holds for the whole move: it never sees a row in two places
	model::RecordOperation operation{ctx.song, model::RenderHold::None};
	const project::EditGuard guard{project::ModelEdit::RowList, clip->noteRows.edits_hold()};
	for (int32_t at = *from; at != to; at += to > at ? 1 : -1) {
		clip->noteRows.swapRows(at, at + (to > at ? 1 : -1));
	}
	// A kit row's place is no record's: the clip's rows are handed over again in their new order
	ctx.song.live.rows.mark(clip_, std::nullopt);
	return Inverse{};
}

std::expected<Inverse, Error> SetNoteRowKitRow::apply(Context& ctx) {
	::InstrumentClip* clip = kit_clip_of(ctx, clip_);
	const std::optional<int32_t> index = clip != nullptr ? row_index(*clip, id_) : std::nullopt;
	if (!index) {
		return std::unexpected(Error::BUG);
	}
	if (kit_row_ && clip->noteRows[*index].doc_kit_row() != kit_row_) {
		bridge::clear_kept_expression(ctx.song, *clip, *kit_row_); // the row takes its new drum's slot clean
	}
	if (const Error error = writes::set_note_row_kit_row(ctx, *clip, id_, kit_row_); error != Error::NONE) {
		return std::unexpected(error);
	}
	static_cast<::Kit&>(*clip->output).rederive_arp_after_rows(*clip); // a held note of the row's old drum ends
	return Inverse{};
}

} // namespace deluge::edits
