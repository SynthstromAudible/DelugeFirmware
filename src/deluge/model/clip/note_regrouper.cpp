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

#include "model/clip/note_regrouper.h"

#include "definitions_cxx.hpp"
#include "model/clip/instrument_clip.h"
#include "model/model_stack.h"
#include "model/note/note.h"
#include "model/note/note_row_vector.h"
#include "model/song/song.h"
#include "music/accidentals.h"
#include "music/anchor_marker.h"
#include "music/regroup.h"
#include "music/scale_change.h"
#include "project/topology/ids.h"
#include "util/exceptions.h"

#include <cstddef>
#include <cstdint>
#include <expected>
#include <iterator>
#include <optional>
#include <utility>
#include <vector>

namespace {

using deluge::music::AnchorMarker;
using deluge::music::RegroupPlanner;

/// A clip's melodic rows as the planner reads them.
struct ClipRows {
	NoteRowVector& rows;

	[[nodiscard]] std::size_t row_count() const { return rows.size(); }
	[[nodiscard]] int32_t pitch(std::size_t row) const { return rows[static_cast<int32_t>(row)].y(); }
	[[nodiscard]] std::size_t note_count(std::size_t row) const { return rows[static_cast<int32_t>(row)].notes.size(); }
	[[nodiscard]] AnchorMarker marker(std::size_t row, std::size_t note) const {
		return rows[static_cast<int32_t>(row)].notes[static_cast<int32_t>(note)].anchor;
	}
};

static_assert(deluge::music::row_source<ClipRows>);

/// A note leaving its row for the one at `pitch`.
struct MovedNote {
	int32_t pitch;
	Note note;
};

/// The row's first note's marker when every note of it is marked; none when any is not, or it is empty.
std::optional<AnchorMarker> lead_marker(const NoteRow& row) {
	if (row.notes.size() == 0) {
		return std::nullopt;
	}
	for (const Note& note : row.notes) {
		if (note.anchor.is_derived()) {
			return std::nullopt;
		}
	}
	return row.notes[0].anchor;
}

/// Adds a copy of @p note to @p row, keeping its lift and marker. Adds nothing if it overlaps a note already there.
void add_moved_note(NoteRow& row, const Note& note, ModelStackWithNoteRow* modelStackWithRow) {
	if (row.attemptNoteAdd(note.pos, note.length, note.velocity, note.probability, note.iterance, note.fill,
	                       modelStackWithRow)
	    == 0) {
		return;
	}
	const auto added = row.notes.lower_bound(note.pos);
	if (added != row.notes.end() && added->pos == note.pos) {
		added->setLift(note.lift);
		added->anchor = note.anchor;
	}
}

} // namespace

std::expected<bool, Error> NoteRegrouper::regroup(const deluge::music::ScaleChange& change,
                                                  deluge::music::AccidentalHandling handling, int32_t pending_transpose,
                                                  std::vector<DetachedRow>* detached) {
	NoteRowVector& noteRows = clip_.noteRows;
	const RegroupPlanner planner{modelStack_->song->project.scale.key, change, handling, pending_transpose};

	// The usual case, with no accidentals anywhere, needs none of the per-note work below
	if (planner.moves_whole_rows(ClipRows{noteRows})) {
		for (int32_t i = 0; i < std::ssize(noteRows); i++) {
			moveRow(noteRows[i], i, planner.whole_row_pitch(noteRows[i].y()));
		}
		return false;
	}

	// Count the notes leaving their rows and get the memory for everything before changing anything: running out half
	// way would leave the rows half moved.
	int32_t numLeaving = 0;
	for (const NoteRow& row : noteRows) {
		const RegroupPlanner::RowPlan plan = planner.plan_row(row.y(), lead_marker(row));
		for (const Note& note : row.notes) {
			if (planner.fate(row.y(), note.anchor, plan).pitch != plan.new_pitch) {
				numLeaving++;
			}
		}
	}
	std::vector<MovedNote> movedNotes;
	std::vector<uint8_t> wasInScale;
	try {
		movedNotes.reserve(numLeaving);
		wasInScale.resize(noteRows.size());
		if (detached != nullptr) {
			detached->reserve(detached->size() + noteRows.size());
		}
	} catch (deluge::exception&) {
		return std::unexpected(Error::INSUFFICIENT_RAM);
	}

	for (int32_t i = 0; i < std::ssize(noteRows); i++) {
		NoteRow& row = noteRows[i];
		const int32_t y = row.y();
		wasInScale[i] = planner.in_old_key(y) ? 1 : 0;
		const RegroupPlanner::RowPlan plan = planner.plan_row(y, lead_marker(row));

		// Sort the notes into those staying in the row, and those moving elsewhere
		bool anyLeaving = false;
		for (int32_t n = std::ssize(row.notes) - 1; n >= 0; n--) {
			Note& note = row.notes[n];
			const RegroupPlanner::NoteFate fate = planner.fate(y, note.anchor, plan);
			if (fate.pitch == plan.new_pitch) {
				note.anchor = fate.marker;
				continue;
			}
			if (!anyLeaving) {
				anyLeaving = true;
				stopRow(row, i);
			}
			MovedNote moved{.pitch = fate.pitch, .note = note};
			moved.note.anchor = fate.marker;
			movedNotes.push_back(moved); // within what was reserved
			row.notes.erase(row.notes.begin() + n);
		}
		moveRow(row, i, plan.new_pitch);
	}

	const bool merged = sortAndMergeRows(wasInScale, detached);

	// Now put the notes which changed row into theirs, making it if need be. A note overlapping one already there is
	// not kept.
	for (const MovedNote& moved : movedNotes) {
		if (moved.pitch < 0 || moved.pitch > kMaxMIDIValue) {
			continue;
		}
		ModelStackWithNoteRow* withRow = clip_.getOrCreateNoteRowForYNote(moved.pitch, modelStack_);
		NoteRow* row = withRow->getNoteRowAllowNull();
		if (row != nullptr && moved.note.pos < withRow->getLoopLength()) {
			add_moved_note(*row, moved.note, withRow);
		}
	}
	if (!movedNotes.empty()) {
		clip_.expectEvent();
	}
	return merged || !movedNotes.empty();
}

void NoteRegrouper::stopRow(NoteRow& row, int32_t rowIndex) {
	ModelStackWithNoteRow* withRow = modelStack_->addNoteRow(clip_.getNoteRowId(&row, rowIndex), &row);
	row.stopCurrentlyPlayingNote(withRow); // otherwise a MIDI note would be left playing
}

void NoteRegrouper::moveRow(NoteRow& row, int32_t rowIndex, int32_t newY) {
	if (newY == row.y()) {
		return;
	}
	stopRow(row, rowIndex);
	row.setY(static_cast<int16_t>(newY));
}

bool NoteRegrouper::sortAndMergeRows(std::vector<uint8_t>& wasInScale, std::vector<DetachedRow>* detached) {
	NoteRowVector& noteRows = clip_.noteRows;

	// Insertion sort: rows are few, and moves small
	for (int32_t i = 1; i < std::ssize(noteRows); i++) {
		for (int32_t j = i; j > 0 && noteRows[j - 1].y() > noteRows[j].y(); j--) {
			noteRows.swapRows(j - 1, j);
			std::swap(wasInScale[j - 1], wasInScale[j]);
		}
	}

	bool merged = false;
	for (int32_t i = 0; i < std::ssize(noteRows); i++) {
		int32_t runEnd = i + 1;
		while (runEnd < std::ssize(noteRows) && noteRows[runEnd].y() == noteRows[i].y()) {
			runEnd++;
		}
		if (runEnd - i < 2) {
			continue;
		}
		merged = true;

		int32_t survivorIndex = i;
		for (int32_t k = i + 1; k < runEnd; k++) {
			const bool stays = deluge::music::survives_merge(
			    {.was_in_scale = wasInScale[survivorIndex] != 0, .notes = noteRows[survivorIndex].notes.size()},
			    {.was_in_scale = wasInScale[k] != 0, .notes = noteRows[k].notes.size()});
			if (!stays) {
				survivorIndex = k;
			}
		}

		NoteRow& survivor = noteRows[survivorIndex];
		const int32_t survivorLoopLength =
		    modelStack_->addNoteRow(clip_.getNoteRowId(&survivor, survivorIndex), &survivor)->getLoopLength();
		for (int32_t k = i; k < runEnd; k++) {
			if (k == survivorIndex) {
				continue;
			}
			NoteRow& source = noteRows[k];
			stopRow(source, k);
			for (const Note& note : source.notes) {
				if (note.pos >= survivorLoopLength) {
					continue;
				}
				// addNoteRow() rewrites the model stack in place, so the survivor's is made again for each note
				ModelStackWithNoteRow* withSurvivor = modelStack_->addNoteRow(
				    clip_.getNoteRowId(&noteRows[survivorIndex], survivorIndex), &noteRows[survivorIndex]);
				add_moved_note(noteRows[survivorIndex], note, withSurvivor);
			}
		}

		// Take the merged-away rows out, highest index first; the survivor ends up at index i
		for (int32_t k = runEnd - 1; k >= i; k--) {
			if (k == survivorIndex) {
				continue;
			}
			const std::optional<deluge::project::NoteRowId> id = noteRows[k].row_id();
			NoteRow taken = clip_.detachNoteRowAtIndex(k);
			if (detached != nullptr) {
				detached->push_back(DetachedRow{.row = std::move(taken), .id = id}); // within what was reserved
			}
			wasInScale.erase(wasInScale.begin() + k);
		}
	}
	return merged;
}
