/*
 * Copyright © 2014-2023 Synthstrom Audible Limited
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
#include "instruments/classic/mod_matrix.h"
#include "model/consequence/consequence.h"
#include "model/edits/cable_model.h"
#include "project/param_address.h"
#include "project/param_node.h"
import std.compat;

/// @brief The undo record of one cable topology edit on one sound: reverting puts the model's cable list as the edit
/// had it (edits::cables::apply), the sound found by its address; the player follows at the publish.
class ConsequenceInstrumentDelta final : public Consequence {
public:
	/// @param owner The sound, as an address with no param (edits::ownerAddressFor).
	/// @param edit  The edit.
	ConsequenceInstrumentDelta(deluge::project::ParamAddress owner, CableEdit edit);
	Error revert(TimeType time, ModelStack* modelStack) override;
	/// @brief Never refuses; says what an added or removed cable's revert leaves its depth's lane holding in
	///        @p lane_states: the lane it brings back, or none where it takes the lane away.
	[[nodiscard]] Error revert_refusal(Song& song, const deluge::project::Baselines* step_end = nullptr,
	                                   deluge::edits::LaneStates* lane_states = nullptr,
	                                   deluge::edits::RecordStates* record_states = nullptr) const override;
	/// @return Whether its revert brings a cable back (an add's redo, a removal's undo), and with it the depth lane a
	///        lane pair of the step then finds: it goes first.
	[[nodiscard]] bool reverts_first() const noexcept override { return moves_cable() && !present_; }
	/// @return Whether its revert takes a cable away (an add's undo, a removal's redo): it goes last, a lane pair of
	///         the step finding the depth lane still there.
	[[nodiscard]] bool reverts_last() const noexcept override { return moves_cable() && present_; }
	/// @return Its own bytes and its lane's node storage.
	[[nodiscard]] std::size_t memory_bytes() const noexcept override {
		return sizeof(*this) + edit_.lane.nodes().capacity() * sizeof(deluge::project::ParamNode);
	}

private:
	/// @return Whether it adds or removes a cable (not a change to one).
	[[nodiscard]] bool moves_cable() const noexcept {
		using Op = deluge::instruments::classic::CableDelta::Op;
		return edit_.delta.op == Op::Add || edit_.delta.op == Op::Remove;
	}

	deluge::project::ParamAddress owner_;
	CableEdit edit_;
	bool present_; ///< Whether the cable it adds or removes is in the list now (its next revert takes it out)
};
