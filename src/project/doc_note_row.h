/*
 * Copyright © 2024 Synthstrom Audible Limited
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

#include "project/doc_note.h"
#include "project/sequence_direction.h"
#include "project/topology/ids.h"
#include "serialization/schema/extras.h"
#include <cstdint>
#include <optional>
#include <vector>

namespace deluge::project {

/// @brief The DOM-owned structural record for one engine NoteRow.
///
/// Owned by its DocClip's `note_rows` pool (stable address); the engine NoteRow holds a non-owning pointer back to
/// it. Field values are seeded from the engine row at bind time, not from these defaults; a new row's colourOffset is
/// set after the bind (`InstrumentClip::colour_new_row`), a loaded or cloned row's comes with it.
struct DocNoteRow {
	int16_t y{0};
	int32_t loop_length_if_independent{0}; ///< 0 = obeys the parent clip's loop length
	int8_t colour_offset{0};
	SequenceDirection sequence_direction{SequenceDirection::FORWARD};
	std::optional<int32_t> bend_range; ///< `bendRange`: a kit row's finger bend, semitones; none = the default
	bool muted{false};

	/// The row's id, minted by the model each time a row is bound (a load, a new row, a clone's copy), every clip's
	/// rows alike, and kept while the row lives; a row made again (as undoing its deletion does) gets a new one. Not
	/// saved.
	std::optional<NoteRowId> row_id;
	/// The kit row a kit clip row plays (its drum's id), kept in step with the engine row's drum
	/// (NoteRow::sync_kit_row()); nullopt for a row with no drum, and for a synth's row.
	std::optional<KitRowId> kit_row;

	/// The row's notes, in order: a decoded document's notes, or the save's projection of the engine's (rebuilt from
	/// the engine note vector at write and freed after, so the live model never holds them twice). Nothing holds a
	/// pointer into it.
	std::vector<DocNote> notes;
	/// Keys a document held here that this firmware does not know, written back unchanged.
	serialization::schema::Extras extras;

	/// Equal when the persistent fields are: row_id is not saved, so it is left out; notes are left out because the
	/// live model holds them only while it saves, so a round trip compares them by the text it writes.
	bool operator==(const DocNoteRow& other) const {
		return y == other.y && loop_length_if_independent == other.loop_length_if_independent
		       && colour_offset == other.colour_offset && sequence_direction == other.sequence_direction
		       && muted == other.muted && kit_row == other.kit_row && extras == other.extras;
	}
};

} // namespace deluge::project
