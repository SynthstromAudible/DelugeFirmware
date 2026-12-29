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

#include "processing/players/clip_player.h"

#include "definitions_cxx.hpp"
#include "libdeluge/system.h"
#include "memory/heaps.h"
#include "model/clip/instrument_clip.h"
#include "model/note/note_row.h"
#include "model/note/row_publication.h"
#include "model/output.h"
#include "model/topology/track_table.h"
#include "playback/playback_handler.h"
#include "processing/players/row_player.h"
#include "project/doc_note_row.h"
#include "project/topology/ids.h"
#include "util/render_model_writes.h"

namespace deluge::players {

#ifdef DELUGE_HOST
uint32_t rowPlayerRoomMisses = 0;
#endif

bool ClipPlayer::reserve_rows(int32_t rows) {
	if (rows <= row_capacity()) {
		return false;
	}
	// The render may be walking the players: they move as the room grows
	AudioExcludedSection section;
	rows_.reserve(static_cast<std::size_t>(rows));
	return true;
}

void ClipPlayer::take_rows(const model::ClipRows* rows, const model::TrackEntry* tracks) noexcept {
	const std::span<const model::ClipRows::Entry> entries =
	    rows != nullptr ? rows->entries() : std::span<const model::ClipRows::Entry>{};
	std::size_t taken = 0;
	for (const model::ClipRows::Entry& entry : entries) {
		const std::size_t i = taken;
		// The row's player where it stood (usually here), moved here; else a fresh one
		std::size_t found = rows_.size();
		for (std::size_t j = i; j < rows_.size(); ++j) {
			if (rows_[j].id == entry.id) {
				found = j;
				break;
			}
		}
		if (found < rows_.size()) {
			std::swap(rows_[i], rows_[found]);
		}
		else if (rows_.size() < rows_.capacity()) {
			// The player here may be a row found further on: it moves to the end, where the search still finds it
			if (i < rows_.size()) {
				rows_.push_back(rows_[i]);
			}
			else {
				rows_.emplace_back();
			}
			rows_[i].reset(entry.id);
		}
		else if (i < rows_.size()) {
			rows_[i].reset(entry.id); // no room for both: the player here goes
		}
		else {
#ifdef DELUGE_HOST
			rowPlayerRoomMisses += static_cast<uint32_t>(entries.size() - i);
#endif
			break;
		}
		RowPlayer& player = rows_[i];
		player.record = entry.record.get();
		player.index = i;
		player.drum = tracks != nullptr && player.record->kit_row ? tracks->drum_of(*player.record->kit_row) : nullptr;
		++taken;
	}
	// The rows after are gone from the table
	rows_.erase(rows_.begin() + static_cast<std::ptrdiff_t>(taken), rows_.end());
}

RowPlayer* ClipPlayer::row_player(project::NoteRowId id) noexcept {
	return const_cast<RowPlayer*>(std::as_const(*this).row_player(id));
}

const RowPlayer* ClipPlayer::row_player(project::NoteRowId id) const noexcept {
	const auto it = std::ranges::find(rows_, id, &RowPlayer::id);
	return it != rows_.end() ? &*it : nullptr;
}

NoteRow* ClipPlayer::model_row_of(const RowPlayer& row) noexcept {
	if (memory::onRenderTier() && !render_walks_rows(clip_)) {
		render_row_list_read();
		return nullptr;
	}
	NoteRowVector& rows = clip_.noteRows;
	if (row.index < rows.size() && rows[row.index].heard_row_id() == row.id) {
		return &rows[row.index];
	}
	for (NoteRow& each : rows) {
		if (each.heard_row_id() == row.id) {
			return &each;
		}
	}
	return nullptr;
}

bool render_walks_rows(const InstrumentClip& clip) {
	return (clip.output != nullptr && clip.output->type == OutputType::KIT) || clip.beingRecordedFromClip != nullptr
	       || (clip.isArrangementOnlyClip() && playbackHandler.recording == RecordingMode::ARRANGEMENT);
}

RowPlayer* row_player_of(InstrumentClip& clip, const NoteRow& row) noexcept {
	const std::optional<project::NoteRowId> id = row.heard_row_id();
	return id ? clip.player().row_player(*id) : nullptr;
}

} // namespace deluge::players
