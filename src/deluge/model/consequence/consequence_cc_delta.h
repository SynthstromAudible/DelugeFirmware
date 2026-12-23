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
#include "model/consequence/consequence.h"
#include "model/edits/midi_cc_model.h"
#include "project/param_address.h"
#include "project/param_node.h"
import std.compat;

/// @brief The undo record of one CC structure edit on one MIDI clip: reverting puts the model's CC list as the edit had
/// it (edits::midi_ccs::apply), the clip found by its address; the collection follows at once.
class ConsequenceCcDelta final : public Consequence {
public:
	/// @param owner The clip, as an address with no param.
	/// @param edit  The edit.
	ConsequenceCcDelta(deluge::project::ParamAddress owner, CcEdit edit);
	Error revert(TimeType time, ModelStack* modelStack) override;
	/// @return Whether its revert makes the lane the step's other records write: a move's, either way (it carries both
	///         lanes it moves, a lane pair of the step finding each where the move left it), or an add's undone lane
	///         coming back.
	[[nodiscard]] bool reverts_first() const noexcept override { return edit_.op == CcEdit::Op::Rekey || !listed_; }
	/// @return Whether its revert takes away the lane the step's other records write (an add's undo): it goes after
	///         them, which find the lane still there.
	[[nodiscard]] bool reverts_last() const noexcept override { return edit_.op == CcEdit::Op::Add && listed_; }
	/// @return Its own bytes and its lane's node storage.
	[[nodiscard]] std::size_t memory_bytes() const noexcept override {
		return sizeof(*this) + edit_.lane.nodes().capacity() * sizeof(deluge::project::ParamNode);
	}

private:
	deluge::project::ParamAddress owner_;
	CcEdit edit_;
	bool listed_{true}; ///< Add: whether the CC is listed now (its next revert takes it out)
};
