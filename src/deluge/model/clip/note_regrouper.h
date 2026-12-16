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
#include "music/accidentals.h"
#include "music/scale_change.h"
#include "project/topology/ids.h"

#include <cstdint>
#include <expected>
#include <optional>
#include <vector>

class InstrumentClip;
class ModelStackWithTimelineCounter;

/// @brief A row a scale change merged away, with the id it held: its undo reattaches it under that id, so an older
///        undo step naming the row finds it.
struct DetachedRow {
	NoteRow row;                                  ///< The row, whole.
	std::optional<deluge::project::NoteRowId> id; ///< The id it held.
};

/// @brief Where a song-wide scale change puts each clip's merged-away rows: its undo keeps them.
class DetachedRowsSink {
public:
	virtual ~DetachedRowsSink() = default;
	/// @return Where @p clip's merged-away rows go, or null to free them.
	virtual std::vector<DetachedRow>* rows_for(InstrumentClip& clip) = 0;
};

/// @brief Applies a scale change to one scale-mode clip's rows, as music::RegroupPlanner decides.
///
/// Every note goes where music::destination() puts it: rows move, notes leaving their row go to the row at their new
/// pitch (made if need be), and rows landing on one pitch merge into one. A clip without accidentals takes the
/// no-allocation path: whole rows move.
class NoteRegrouper {
public:
	/// @param clip       A scale-mode clip of the song @p modelStack names; the song's key is still the one before.
	/// @param modelStack The clip's model stack.
	NoteRegrouper(InstrumentClip& clip, ModelStackWithTimelineCounter* modelStack)
	    : clip_(clip), modelStack_(modelStack) {}

	/// @brief Moves the clip's notes for @p change. Does not touch yScroll.
	/// @param change            The change; its target is the scale after it.
	/// @param handling          What it does with accidentals.
	/// @param pending_transpose A uniform shift in semitones the caller applies to every row and to the key's root
	/// after
	///                          (an in-key transpose does): markers are chosen for the key as it will be then.
	/// @param detached          Receives, unbound from the document and whole (notes, param manager, row settings),
	///                          each row a merge takes away; null to free them.
	/// @return Whether rows were restructured (a note changed row, or rows merged); Error::INSUFFICIENT_RAM with
	///         nothing changed when there was no room to plan the moves.
	[[nodiscard]] std::expected<bool, Error> regroup(const deluge::music::ScaleChange& change,
	                                                 deluge::music::AccidentalHandling handling,
	                                                 int32_t pending_transpose = 0,
	                                                 std::vector<DetachedRow>* detached = nullptr);

private:
	void moveRow(NoteRow& row, int32_t rowIndex, int32_t newY);
	/// Restores ascending pitch order and merges rows that share a pitch. @return Whether any merged.
	bool sortAndMergeRows(std::vector<uint8_t>& wasInScale, std::vector<DetachedRow>* detached);
	void stopRow(NoteRow& row, int32_t rowIndex);

	InstrumentClip& clip_;
	ModelStackWithTimelineCounter* modelStack_;
};
