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

#include "project/iterance.h"
#include "project/note_probability.h"
#include "project/note_sequence.h"
#include "project/parts.h"
#include "project/sequence_direction.h"
#include "project/topology/ids.h"
#include "serialization/schema/extras.h"
import std.compat;

namespace deluge::project {

/// @brief What a note placed on a row takes: the row's own probability, iterance and fill, which the row editor turns.
///        Not saved (a loaded row takes these defaults).
struct NoteDefaults {
	uint8_t probability{static_cast<uint8_t>(kProbabilityValueCount)}; ///< With its latch bit.
	Iterance iterance{kIteranceOff};
	uint8_t fill{std::to_underlying(FillMode::OFF)};
	bool operator==(const NoteDefaults&) const = default;
};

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
	/// The row's note defaults. Not saved.
	NoteDefaults note_defaults;

	/// The row's id, minted by the model each time a row is bound (a load, a new row, a clone's copy), every clip's
	/// rows alike, and kept while the row lives; a row an undo makes again takes the id its record holds. Not saved.
	std::optional<NoteRowId> row_id;
	/// The kit row a kit clip row plays (its drum's id), kept in step with the engine row's drum
	/// (NoteRow::sync_kit_row()); nullopt for a row with no drum, and for a synth's row.
	std::optional<KitRowId> kit_row;
	/// The clip the row is a row of, set when the row is bound: with row_id, the row's address for an undo step. Not
	/// saved.
	ClipId clip{};

	/// The row's notes, in time order. The record owns them: a bound engine row reads and writes them here
	/// (NoteRow::notes()), and a save writes them from here.
	NoteSequence notes;
	/// Keys a document held here that this firmware does not know, written back unchanged.
	serialization::schema::Extras extras;

	/// Equal when the row's own fields are: row_id, clip and note_defaults, which are not saved, are left out;
	/// bend_range and notes are left out, the notes compared on their own where a caller needs them (a round trip
	/// compares them by the text it writes). An undo compares rows by same_as().
	bool operator==(const DocNoteRow& other) const {
		return y == other.y && loop_length_if_independent == other.loop_length_if_independent
		       && colour_offset == other.colour_offset && sequence_direction == other.sequence_direction
		       && muted == other.muted && kit_row == other.kit_row && extras == other.extras;
	}
	/// @return Whether @p other holds the same row an undo step would: every field the row's restore puts back, and
	///         its notes. Notes two rows share chunks of are not read.
	[[nodiscard]] bool same_as(const DocNoteRow& other) const {
		return *this == other && bend_range == other.bend_range && note_defaults == other.note_defaults
		       && notes == other.notes;
	}

	/// @return Every member, for an undo's restore part by part (parts.h): the notes restore note by note.
	auto parts() {
		return std::tie(y, loop_length_if_independent, colour_offset, sequence_direction, bend_range, muted,
		                note_defaults, row_id, kit_row, clip, notes, extras);
	}
	[[nodiscard]] auto parts() const {
		return std::tie(y, loop_length_if_independent, colour_offset, sequence_direction, bend_range, muted,
		                note_defaults, row_id, kit_row, clip, notes, extras);
	}

	/// @return A copy whose notes share this row's chunks: what an undo step holds of the row.
	[[nodiscard]] DocNoteRow version() const { return with_notes(notes.share()); }
	/// @return As version(), but holding copies of the notes' first and last chunks: what a step holds of a live row,
	///         and what a restore leaves live, so the live row's ends are never shared. A take, which may begin on the
	///         render, writes a row at its ends, and so never copies (allocates) a chunk there.
	[[nodiscard]] DocNoteRow version_with_own_ends() const { return with_notes(notes.share_with_own_ends()); }

	/// @return The heap the row holds beyond its own bytes: its notes' chunks.
	[[nodiscard]] std::size_t heap_bytes() const noexcept { return notes.memory_bytes(); }

	/// @return Whether no note of @p row overlaps the next: a restore leaving two overlapping is refused. A last note
	///         whose tail wraps past the loop's end into the first note is not judged: the record holds no loop length.
	friend bool validate(const DocNoteRow& row) {
		const NoteSequence& notes = row.notes;
		for (std::size_t i = 1; i < notes.size(); i++) {
			if (notes[i - 1].pos + notes[i - 1].length > notes[i].pos) {
				return false;
			}
		}
		return true;
	}

private:
	[[nodiscard]] DocNoteRow with_notes(NoteSequence shared) const {
		DocNoteRow copy;
		copy.y = y;
		copy.loop_length_if_independent = loop_length_if_independent;
		copy.colour_offset = colour_offset;
		copy.sequence_direction = sequence_direction;
		copy.bend_range = bend_range;
		copy.muted = muted;
		copy.note_defaults = note_defaults;
		copy.row_id = row_id;
		copy.kit_row = kit_row;
		copy.clip = clip;
		copy.notes = std::move(shared);
		copy.extras = extras;
		return copy;
	}
};

static_assert(parts_cover<DocNoteRow>(), "every member of DocNoteRow is in its parts()");

} // namespace deluge::project
