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

#include "base/error.h"
#include "definitions_cxx.hpp"
#include "instruments/classic/mod_matrix.h"
#include "model/edits/cable_model.h"
#include "model/edits/edit.h"
#include "model/project_bridge/lane_target.h"
#include "project/param_address.h"
#include "synth/modulation/cable.h"

#include <cstddef>
#include <optional>

class Song;

namespace deluge::edits {

/// @brief Record @p edit, a cable change of the sound at @p owner, into the open parameter-change Action, so a depth
/// change and the topology change it caused undo as one step.
void recordCableEdit(const project::ParamAddress& owner, CableEdit edit);
/// @brief recordCableEdit() for the sound @p lane's owner is: its address from the lane, no engine stack.
void recordCableEdit(const bridge::LaneTarget& lane, CableEdit edit);

/// @brief The depth lane of the cable from @p source to @p target on the sound at @p owner, for a write: the
/// create-on-edit policy adds the cable to the model first when it is missing (recorded into the open Action), and the
/// sound's set takes it from the list at once so the depth exists; the compile waits for the publish.
/// @return The depth's lane, or none where @p owner is not a sound or the cable could not be added.
[[nodiscard]] std::optional<bridge::LaneTarget> cableDepthLaneForEdit(::Song& song, const project::ParamAddress& owner,
                                                                      PatchSource source,
                                                                      deluge::synth::CableTarget target);

/// @brief Delete-at-zero, after a write to a cable's depth: the cable goes, recorded into the open Action, when its
/// depth is 0 with no automation and the clip is its output's active one. Does nothing for any other param.
/// @param lane The lane just written, resolved for this call.
void settleCableDepth(const bridge::LaneTarget& lane);

/// @brief One cable topology op on one sound, by its owner's address, as an Edit: a model edit (edits::cables) the
/// player follows at the publish. An index is a place in the model's list (edit order).
class EditCable final : public Edit {
public:
	static EditCable add(project::ParamAddress owner, deluge::synth::CableRecord cable);
	static EditCable remove(project::ParamAddress owner, size_t index);
	static EditCable setPolarity(project::ParamAddress owner, size_t index, deluge::synth::CablePolarity polarity);
	static EditCable reroute(project::ParamAddress owner, size_t index, deluge::synth::CableTarget target);

	/// @return Error::UNSPECIFIED where the owner is not a sound or the mod matrix refuses the op.
	Error apply(Context& ctx) override;

private:
	EditCable(project::ParamAddress owner, deluge::instruments::classic::CableDelta::Op op,
	          deluge::synth::CableRecord cable, size_t index)
	    : op_(op), cable_(cable), index_(index), owner_(owner) {}

	deluge::instruments::classic::CableDelta::Op op_;
	deluge::synth::CableRecord cable_;
	size_t index_;
	project::ParamAddress owner_;
};

} // namespace deluge::edits
