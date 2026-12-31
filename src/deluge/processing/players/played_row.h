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

#pragma once

#include "definitions_cxx.hpp"
#include "model/note/note_row.h"
#include "model/note/note_vector.h"
#include "model/note/row_params.h"
#include "processing/players/row_player.h"
#include "project/doc_note_row.h"
#include "project/iterance.h"

import std.compat;

class Drum;

namespace deluge::players {

/// @brief A row as its clip player plays it: the row's player, and what it plays from: its published record, or its
///        model row where the render still walks the clip's rows (a kit's, a take's) or off the render (the model's
///        record, so a held follow-up hears its own edit).
struct PlayedRow {
	/// The row's player: never null while the row plays (a scratch for a model row with none).
	RowPlayer* player{};
	/// The row in the model; null for a row played from its published record alone.
	NoteRow* model{};
	/// The published record a row with no model row plays from.
	const project::DocNoteRow* record{};
	/// The row's id in a model stack (ModelStackWithNoteRow::noteRowId): a kit row's index, a melodic row's y.
	int32_t stack_id{};
	/// Whether stack_id is a kit row's slot, the row played from its published record (its stack is addKitSlot()'s).
	bool kit_slot{false};
	/// Whether player is a scratch, which a pending note-on must not keep.
	bool scratch{false};

	[[nodiscard]] const NoteVector& notes() const noexcept {
		return model != nullptr ? model->heard_notes() : record->notes;
	}
	[[nodiscard]] int16_t y() const noexcept { return model != nullptr ? model->heard_y() : record->y; }
	[[nodiscard]] bool muted() const noexcept { return model != nullptr ? model->heard_muted() : record->muted; }
	/// The row's own length (0: the clip's).
	[[nodiscard]] int32_t loop_length() const noexcept {
		return model != nullptr ? model->heard_loop_length() : record->loop_length_if_independent;
	}
	[[nodiscard]] SequenceDirection direction() const noexcept {
		return model != nullptr ? model->heard_direction() : record->sequence_direction;
	}
	/// Whether the row plays from its own position (NoteRow::hasIndependentPlayPos()).
	[[nodiscard]] bool independent() const noexcept {
		return loop_length() != 0 || direction() != SequenceDirection::OBEY_PARENT;
	}
	/// How many of the row's notes play within @p length: all, but on a take's row holding a repeat past it.
	[[nodiscard]] int32_t played_until(int32_t length) const {
		return model != nullptr ? model->played_until(length) : static_cast<int32_t>(std::ssize(record->notes));
	}
	[[nodiscard]] Drum* drum() const noexcept { return model != nullptr ? model->drum : player->drum; }
	/// The row's params: its model row's, else its player's box (a kit row played as published), else none.
	[[nodiscard]] ParamManagerForTimeline* params() const noexcept {
		if (model != nullptr) {
			return &model->params();
		}
		return player != nullptr && player->params != nullptr ? &player->params->manager : nullptr;
	}
};

/// A note-on a row's step found, sent once every row has stepped and its probability is decided.
struct PendingNoteOn {
	PlayedRow row;          ///< its player null where the row played from a scratch
	int32_t repeat_count{}; ///< the row's repeat count when the note-on was found: what its iterance tests
	uint32_t sampleSyncLength{};
	int32_t ticksLate{};
	uint8_t probability{};
	uint8_t velocity{};
	project::Iterance iterance;
	uint8_t fill{};
};

struct PendingNoteOnList {
	PendingNoteOn pendingNoteOns[kMaxNumNoteOnsPending];
	uint8_t count{};
};

} // namespace deluge::players
