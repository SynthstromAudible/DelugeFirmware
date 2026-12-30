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
#include "base/function_ref.h"
#include "definitions_cxx.hpp"
#include "instruments/classic/mod_matrix.h"
#include "model/edits/cable_model.h"
#include "model/edits/edit.h"
#include "model/project_bridge/lane_target.h"
#include "project/param_address.h"

import std.compat;
import deluge.instruments.classic.patch;

class Song;

namespace deluge::edits {

/// @brief Runs @p write, a cable edit of the sound at @p owner, in the structure step (edits::in_structure_step), so a
/// depth change and the topology change it caused undo as one step: the owner's manager pair holds the list, and each
/// depth lane the sound holds, and @p arriving's where it lacks it, is noted first, a pair of the step's lane record
/// where the edit makes, moves or drops it.
/// @return What @p write returns.
std::optional<CableEdit> cableEditInStep(::Song& song, const project::ParamAddress& owner,
                                         std::optional<deluge::instruments::classic::patch::CableRecord> arriving,
                                         deluge::base::function_ref<std::optional<CableEdit>()> write);

/// @brief The depth lane of the cable from @p source to @p target on the sound at @p owner, for a write: the
/// create-on-edit policy adds the cable to the model first when it is missing (recorded into the open Action), and the
/// sound's set takes it from the list at once so the depth exists; the compile waits for the publish.
/// @return The depth's lane, or none where @p owner is not a sound or the cable could not be added.
[[nodiscard]] std::optional<bridge::LaneTarget>
cableDepthLaneForEdit(::Song& song, const project::ParamAddress& owner, PatchSource source,
                      deluge::instruments::classic::patch::CableTarget target);

/// @brief Delete-at-zero, after a write to a cable's depth: the cable goes, recorded into the open Action, when its
/// depth is 0 with no automation and the clip is its output's active one. Does nothing for any other param.
/// @param lane The lane just written, resolved for this call.
void settleCableDepth(const bridge::LaneTarget& lane);

/// @brief One cable topology op on one sound, by its owner's address, as an Edit: a model edit (edits::cables) the
/// player follows at the publish. An index is a place in the model's list (edit order).
class EditCable final : public Edit {
public:
	static EditCable add(project::ParamAddress owner, deluge::instruments::classic::patch::CableRecord cable);
	static EditCable remove(project::ParamAddress owner, size_t index);
	static EditCable setPolarity(project::ParamAddress owner, size_t index,
	                             deluge::instruments::classic::patch::CablePolarity polarity);
	static EditCable reroute(project::ParamAddress owner, size_t index,
	                         deluge::instruments::classic::patch::CableTarget target);

	/// @return Error::UNSPECIFIED where the owner is not a sound or the mod matrix refuses the op.
	Error apply(Context& ctx) override;

private:
	EditCable(project::ParamAddress owner, deluge::instruments::classic::CableDelta::Op op,
	          deluge::instruments::classic::patch::CableRecord cable, size_t index)
	    : op_(op), cable_(cable), index_(index), owner_(owner) {}

	deluge::instruments::classic::CableDelta::Op op_;
	deluge::instruments::classic::patch::CableRecord cable_;
	size_t index_;
	project::ParamAddress owner_;
};

} // namespace deluge::edits
