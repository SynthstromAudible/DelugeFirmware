/*
 * Copyright © 2017-2023 Synthstrom Audible Limited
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
#include "modulation/automation/auto_param.h"
#include "project/param_address.h"
#include "project/param_automation.h"
#include "project/param_node.h"
#include <cstddef>

class ModelStackWithAutoParam;
class Song;

/// @brief The undo record of one param lane: its address and whichever of its states (before or after) the lane does
/// not hold now.
class ConsequenceParamChange final : public Consequence {
public:
	/// @param address   The lane's address.
	/// @param song      The song it is in, whose player's value is captured.
	/// @param lane      The lane's store, whose base and nodes are captured.
	/// @param stealData Leave the lane with no nodes (the caller is clearing them); either way the record shares the
	///                  lane's version, copying nothing.
	ConsequenceParamChange(deluge::project::ParamAddress address, ::Song& song, deluge::project::DocAutoParam& lane,
	                       bool stealData);
	/// @brief Swap the stored state with the lane's, found by its address exactly (bridge::lane_exact); a lane
	/// that no longer resolves is left alone.
	Error revert(TimeType time, ModelStack* modelStackWithSong) override;
	/// @brief Never refuses; tells @p lane_states the id its swap leaves the lane holding, so a recorded edit older
	///        in the step is judged against it.
	[[nodiscard]] Error revert_refusal(Song& song, const deluge::project::Baselines* step_end,
	                                   deluge::edits::LaneStates* lane_states,
	                                   deluge::edits::RecordStates* record_states) const override;
	/// @return Its own bytes and its version's nodes: the copy the lane's next write makes while the record holds it.
	[[nodiscard]] std::size_t memory_bytes() const noexcept override {
		return sizeof(*this) + (state.version->nodes.capacity() * sizeof(deluge::project::RelativeParamNode));
	}

	deluge::project::ParamAddress address;
	AutoParamState state;
};
