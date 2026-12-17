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
#include "model/consequence/consequence.h"
#include "model/edits/cable_model.h"
#include "project/param_address.h"
#include "project/param_node.h"
#include <cstddef>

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
	/// @return Its own bytes and its lane's node storage.
	[[nodiscard]] std::size_t memory_bytes() const noexcept override {
		return sizeof(*this) + edit_.lane.nodes().capacity() * sizeof(deluge::project::ParamNode);
	}

private:
	deluge::project::ParamAddress owner_;
	CableEdit edit_;
};
