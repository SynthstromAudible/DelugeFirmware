/*
 * Copyright © 2020-2023 Synthstrom Audible Limited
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

#include "project/topology/ids.h"

#include <optional>

#include "model/consequence/consequence.h"

class Action;
class ModelStackWithNoteRow;

class InstrumentClip;
class ConsequenceNoteRowLength final : public Consequence {
public:
	ConsequenceNoteRowLength(InstrumentClip& clip, int32_t newNoteRowId, int32_t newLength);
	Error revert(TimeType time, ModelStack* modelStack) override;
	/// @return Its own bytes: it holds nothing else.
	[[nodiscard]] std::size_t memory_bytes() const noexcept override { return sizeof(*this); }
	void performChange(ModelStackWithNoteRow* modelStack, Action* actionToRecordTo, int32_t oldPos,
	                   bool hadIndependentPlayPosBefore);
	int32_t backedUpLength;
	/// The row, by its id, which finds it again after the rows move; none for a row with no id, which undo cannot find.
	std::optional<deluge::project::NoteRowId> rowId;
	/// The clip the row is in, whatever clip is current when this reverts.
	InstrumentClip* clip;
};
