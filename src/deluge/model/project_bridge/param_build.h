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

#include "base/function_ref.h"
#include "model/project_bridge/param_tree.h"

class Clip;
class ParamManagerForTimeline;
class Song;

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

/// @brief @p manager leaves @p owner for @p clip: its lanes stay in the model at their key, and its main collections
/// go (its expression set stays with the clip, on a store of its own). An owner without a key yet holds the set itself.
/// An owner left with no clip and no clipless set gets a view of its first parked lanes unless @p view is false (a new
/// drum parking its defaults for the row that takes them at once).  [interaction]
void park_params(::Song& song, const ParamOwner& owner, Clip& clip, ParamManagerForTimeline& manager, bool view = true);

/// @brief park_params() keeping @p manager's collections: its lanes stay in the model at their key, and the
/// collections stay with @p manager, whose box a published table may name until the render's take; they go with it.
/// The owner's view of its parked lanes is the caller's to show, with show_parked_lanes(), once @p manager has left
/// the row that held it: until then the row still plays the owner.
/// @return False, having done nothing, for an owner without a key yet, whose parking hands the collections over.
/// [interaction]
[[nodiscard]] bool park_lanes(::Song& song, const ParamOwner& owner, Clip& clip, ParamManagerForTimeline& manager);

/// @brief @p owner, with no clip and no clipless set, gets a view of its first parked lanes (park_params' view; an
/// output woken from the pool with its lanes all keyed by clips that are away).  [interaction]
void show_parked_lanes(::Song& song, const ParamOwner& owner);

/// @brief @p into (holding at most an expression set) takes the params @p clip parks on @p owner, in main's order: its
/// own parked lanes; else the owner's clipless set, moved in; else the first parked lanes of another of the owner's
/// clips, moved to this clip's key. Built from the model, bound to the clip's key; not trimmed.
/// @return False when there is nothing to take.  [interaction]
[[nodiscard]] bool take_parked(::Song& song, const ParamOwner& owner, Clip& clip, ParamManagerForTimeline& into);

/// @brief [interaction] Whether take_parked would find @p clip's params with @p owner, taking nothing: a revert's
///        pairs may put a clip back before the pairs that hold its lanes on that owner (the clips stage waits for
///        them).
[[nodiscard]] bool can_take_parked(::Song& song, const ParamOwner& owner, const Clip& clip);

/// @brief A clip is gone for good (@p clip, about to be destroyed): each owner's lanes for it become the owner's
/// clipless lanes, replacing any (an audio clip's, its track's), and each such owner's clipless set is rebuilt from
/// them. Expression is not taken.  [interaction]
void clip_destroyed(::Song& song, Clip& clip);

/// @brief Call @p visit with a manager built over each of @p owner's parked lanes (bound to them, so what it writes
/// lands there), the manager dropped after.  [interaction]
void for_each_parked(::Song& song, const ParamOwner& owner,
                     deluge::base::function_ref<void(ParamManagerForTimeline&)> visit);

/// @brief Bind @p owner's clipless set to its (owner, none) lanes, once the owner has its id: the manager's lanes
/// become the model's there. Does nothing for an owner without an id or a clipless set.  [interaction]
void bind_clipless(::Song& song, const ParamOwner& owner);

/// @brief Bind every owner's clipless set in @p song (bind_clipless), sound drums included.  [interaction]
void bind_all_clipless(::Song& song);

/// @brief Name, for every collection of @p song's clips, rows and clipless sets, the owner whose baselines its lanes
/// are offsets from (frame_by_owner), the lanes left as they are: a song as read, before its baselines are taken.
/// [interaction]
void frame_all_by_owner(::Song& song);

/// @brief Make every collection of @p song's clips, rows and clipless sets offsets from the owner its topology names
/// now (rebase_to_owner), each value kept: a clip whose track was given its id after the clip was bound, or that moved
/// to another track, reads that track's baselines from here on. [interaction]
void rebase_all_to_owner(::Song& song);

/// @brief Call @p visit with the tree key and manager of each of @p song's clips, drum rows and clipless sets that
/// holds collections. [interaction]
void for_each_tree_manager(::Song& song, deluge::base::function_ref<void(const ParamOwnerKey&, ParamManager&)> visit);

/// @brief Drop every set held or parked for a clip (before a load frees RAM): sets owners hold for clips, the lanes the
/// model parks for clips no listed clip plays, views of them, and MIDI clips' parked lanes. Clipless sets stay.
/// [interaction]
void drop_clip_keyed_params(::Song& song);

/// @brief Whether @p owner has params somewhere a clip can take them: its clipless set, the song's backup (an owner not
/// adopted yet), or lanes the model parks for it.  [interaction]
[[nodiscard]] bool has_params(::Song& song, const ParamOwner& owner);

/// @brief Copy the lanes at @p from (cables and CCs included) to @p to, replacing any there.  [interaction]
void copy_lanes(project::Song& project, const ParamOwnerKey& from, const ParamOwnerKey& to);

} // namespace deluge::bridge
