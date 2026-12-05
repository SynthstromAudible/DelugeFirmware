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

/// @file
/// @brief A param manager built from the model: the lanes at a tree key are the truth, and the manager plays them.

#include "model/project_bridge/param_tree.h"

class ParamManagerForTimeline;

namespace deluge::bridge {

/// @brief Make @p into a manager for @p owner's kind, bound to the lanes at @p key, every param playing its lane's
/// base.
///
/// The kind's collections: a synth's and a sound drum's unpatched, patched, cables and arp; a kit's unpatched FX and
/// arp; a MIDI clip's CCs and arp; a CV clip's, a MIDI drum's and a gate drum's arp; an audio clip's or track's
/// unpatched set; plus an expression set when the model holds one. The cables and CCs are the ones the model names.
/// A collection the model holds no lanes for starts at the kind's defaults, and they become its lanes.
/// @pre @p into holds no collections.
/// @return False on allocation failure, with @p into left holding nothing.  [interaction]
[[nodiscard]] bool build_from_model(project::Song& project, const ParamOwner& owner, const ParamOwnerKey& key,
                                    ParamManagerForTimeline& into);

/// @brief Copy the lanes at @p from (cables and CCs included) to @p to, replacing any there.  [interaction]
void copy_lanes(project::Song& project, const ParamOwnerKey& from, const ParamOwnerKey& to);

} // namespace deluge::bridge
