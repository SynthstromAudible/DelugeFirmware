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
// Row publication's take of a staged batch and what it reaches: the render runs it, so it stays in SRAM (the
// interaction tier also runs it with the render held off). Publishing (row_publication.cpp) runs from SDRAM
// (sdram_sources.txt).

#include "model/clip/instrument_clip.h"
#include "model/note/note_row.h"
#include "model/note/row_publication.h"
#include "model/topology/topology_publication.h"
#include "model/topology/track_table.h"
#include "playback/playback_handler.h"
#include "processing/players/clip_player.h"
#include "project/doc_note_row.h"
#include "project/topology/ids.h"

namespace deluge::model {

namespace {

/// @brief Points each of @p clip's rows at its entry in @p rows (none: at nothing).
void bind(InstrumentClip& clip, const ClipRows* rows) noexcept {
	const int32_t count = static_cast<int32_t>(clip.noteRows.size());
	for (int32_t i = 0; i < count; ++i) {
		NoteRow* row = &clip.noteRows[static_cast<std::size_t>(i)];
		const std::optional<project::NoteRowId> id = row->heard_row_id();
		row->bind_played(rows != nullptr && id ? rows->find(row->record_address(), *id, static_cast<std::size_t>(i))
		                                       : nullptr);
	}
}

} // namespace

const project::DocNoteRow* ClipRows::find(const project::DocNoteRow* source, project::NoteRowId id,
                                          std::size_t hint) const noexcept {
	const auto matches = [&](std::size_t at) {
		return at < rows.size() && rows[at].source == source && rows[at].id == id;
	};
	// A row made or dropped above this one moves it by one
	for (const std::size_t at : {hint, hint - 1, hint + 1}) {
		if (matches(at)) {
			return rows[at].record.get();
		}
	}
	for (const Entry& entry : rows) {
		if (entry.source == source && entry.id == id) {
			return entry.record.get();
		}
	}
	return nullptr;
}

void RowBatch::took(std::size_t i, ClipRows* displaced) const noexcept {
	displaced_[i] = displaced;
	taken_ = true;
}

void RowPublishing::take(::Song& song) noexcept {
	if (!batch_.take_staged([&](const RowBatch& in) noexcept { return in.song == &song; })) {
		return;
	}
	const RowBatch* batch = batch_.current();
	if (batch->topology_generation) {
		take_staged_topology(song, *batch->topology_generation);
	}
	if (batch->tracks) {
		take_staged_tracks(song);
	}
	for (std::size_t i = 0; i < batch->entries.size(); ++i) {
		const RowBatch::Entry& entry = batch->entries[i];
		batch->took(i, entry.clip->played_rows.exchange(entry.rows, std::memory_order_acq_rel));
		bind(*entry.clip, entry.rows);
		const TrackTable* tracks = tracks_table_of(song);
		entry.clip->player().take_rows(entry.rows, tracks != nullptr && entry.clip->output != nullptr
		                                               ? tracks->find(*entry.clip->output)
													   : nullptr);
		if (entry.expect) {
			// The clip's next events, found again from its new rows: an edit asked, before they reached the render
			entry.clip->ticksTilNextNoteRowEvent = 0;
			playbackHandler.expectEventRendered();
		}
	}
}

} // namespace deluge::model
