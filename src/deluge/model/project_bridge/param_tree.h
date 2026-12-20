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
/// @brief Where a param manager's lanes live in the model: its tree key, and binding a manager to it.
///
/// Every collection of a played manager reads and writes its lanes in the model's tree (`BackedParams` for a synth's,
/// a kit's own and a drum's, `ClipParams` for an audio, MIDI or CV clip's), so the model holds every clip's values
/// whether or not its manager exists.

#include "project/backed_params.h"
#include "project/param_address.h"
#include "project/topology/ids.h"
import std;

class Clip;
class Song;
class Drum;
class NoteRow;
class Output;
class ParamCollection;
class ParamManager;

namespace deluge::project {
struct DocParamManager;
struct Song;
} // namespace deluge::project

namespace deluge::bridge {

/// @brief What owns a param manager's values: a track's device (its output), or a kit row's drum.
using ParamOwner = std::variant<Output*, Drum*>;

/// @brief A manager's key in the model's tree: (instrument or drum, clip or none) in `BackedParams`, or a clip in
/// `ClipParams`.
using ParamOwnerKey = std::variant<project::BackedParamKey, project::ClipId>;

/// @brief The tree key a manager of @p owner for @p clip binds to.
///
/// A drum's: (drum, clip). An audio, MIDI or CV clip's: the clip. A synth or kit clip's: (instrument, clip). An owner
/// with no clip: (owner, none).
/// @return The key, or nullopt when an id is missing (an owner the song has not adopted).
[[nodiscard]] std::optional<ParamOwnerKey> tree_key_for(const ParamOwner& owner, const Clip* clip);

/// @brief The model's lanes at @p key, to write: created empty when absent, copied first while an undo step holds them.
/// [interaction]
project::DocParamManager& tree_slot(project::Song& project, const ParamOwnerKey& key);

/// @brief The model's lanes at @p key, to write (copied first while an undo step holds them), or nullptr when the
/// model holds none.  [interaction]
[[nodiscard]] project::DocParamManager* find_tree_slot(project::Song& project, const ParamOwnerKey& key);

/// @brief The model's lanes at @p key, to read, or nullptr when the model holds none.  [interaction]
[[nodiscard]] const project::DocParamManager* read_tree_slot(const project::Song& project, const ParamOwnerKey& key);

/// @brief Bind every collection of @p manager to the tree slots of @p key, moving the manager's lanes there: the
/// manager is the truth, and replaces whatever the slots held. A collection already bound there is left alone.
/// [interaction]
void bind_to_tree(project::Song& project, const ParamOwnerKey& key, ParamManager& manager);

/// @brief The owner whose baselines the lanes of @p key are offsets from (project::baseline_owner_of).
[[nodiscard]] std::optional<project::OwnerId> baseline_owner_of(const project::Song& project, const ParamOwnerKey& key);

/// @brief Make every collection of @p manager hold its lanes as offsets from the baselines of @p key's owner, each
/// value kept (ParamCollection::rebaseTo()). [interaction]
void rebase_to_owner(project::Song& project, const ParamOwnerKey& key, ParamManager& manager);

/// @brief Name @p key's owner as the one whose baselines every collection of @p manager reads, its lanes left as they
/// are: they are already the slot's. [interaction]
void frame_by_owner(project::Song& project, const ParamOwnerKey& key, ParamManager& manager);

/// @brief Bind @p clip's manager, and each of its drum rows' managers, to their tree keys (bind_to_tree). An owner
/// without an id, a melodic row and an empty manager are left alone.  [interaction]
void bind_clip_to_tree(project::Song& project, Clip& clip);

/// @brief Bind @p row's manager (a drum row of @p clip) to its tree key. Does nothing for a melodic row.
/// [interaction]
void bind_row_to_tree(project::Song& project, Clip& clip, NoteRow& row);

/// @brief Drop @p owner's lanes from the model (its death), first moving every listed clip's and drum row's binding
/// off them: each binds to its own key, or to stores it owns when its owner has no key yet or is @p owner. A manager
/// a clip carried to another owner would otherwise outlive the slot it reads.  [interaction]
void release_owner_lanes(::Song& song, const project::OwnerId& owner);

/// @return Whether @p collection, found unbound on a clip, is one made after its manager was bound: an expression set,
///         made on demand (MPE input, with no owner in hand) and bound on its first touch.
[[nodiscard]] bool binds_on_first_touch(ParamCollection& collection);

/// @return Whether every collection of @p manager reads its lanes from the tree; an expression set, made on demand
///         and bound on its first touch, is not asked.
[[nodiscard]] bool bound_to_tree(const ParamManager& manager);

} // namespace deluge::bridge
