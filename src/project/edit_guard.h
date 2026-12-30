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

import std.compat;

/// @brief Begin a structural edit: the host excludes the render (unless the caller is the render itself) for a kind of
/// edit whose container the render reads in place; supplied by the host at link time.
/// @param kind What is edited: a deluge::project::ModelEdit.
/// @return Whether it excluded, and so must be exited.
extern "C" bool deluge_model_edit_enter(uint8_t kind) noexcept;

/// @brief End an edit begun by deluge_model_edit_enter, and its exclusion if @p entered.
extern "C" void deluge_model_edit_exit(bool entered) noexcept;

/// @brief How many edits begun by deluge_model_edit_enter the calling context is inside, whether or not they excluded
/// the render; supplied by the host at link time.
extern "C" int32_t deluge_model_edit_depth() noexcept;

/// @brief How many edits begun by deluge_model_edit_enter excluded the render, since boot: a count kept where
/// ALPHA_OR_BETA_VERSION or the host build is, 0 elsewhere; supplied by the host at link time.
extern "C" uint32_t deluge_model_edits_held() noexcept;

/// @brief Host builds: a reach into a clip's row list (@p walked: whether the render walks it), for the host's probe,
/// which counts a reach the render makes into a list it plays only as published; supplied by the host at link time.
extern "C" void deluge_model_row_list_reached(bool walked) noexcept;

/// @brief Whether the render may walk any clip's row list now, whatever the list's own walk flag says: while the song
/// records, a take walks its rows and its source's, and a linear recording its clip's, from the moment the render
/// starts one. Supplied at link time (the playback handler's).
extern "C" bool deluge_model_row_lists_walked() noexcept;

/// @brief Report one structural edit to the host's probe, which counts any made while the render could read the
/// container mid-edit; supplied by the host at link time.
/// @param kind What was edited: a deluge::project::ModelEdit.
extern "C" void deluge_model_note_structural_edit(uint8_t kind) noexcept;

namespace deluge::project {

/// @brief What a structural edit was made to, for the host's probe.
enum class ModelEdit : uint8_t {
	Nodes,           ///< one op on an OrderedPosVector the render walks (notes, note rows), or a record's version swap
	ParamStore,      ///< a param manager's store, which the render reads only as published: the clip and backed-param
	                 ///< maps, a manager's sets, cables and lanes
	NodeKernel,      ///< a compound automation-node edit (a param_edit.h kernel): its node ops and the index arithmetic
	                 ///< between them
	NodesAtIndex,    ///< an insert or erase at an index on an automation node vector: the index was worked out before
	                 ///< the op, so the op belongs inside a compound edit (NodeKernel) that spans both
	Topology,        ///< one op on a vector of the song's topology (an output's clip instances)
	LaneNodes,       ///< one op on an automation lane's node vector
	Records,         ///< a record store's map (the owners' records, the baselines tables), a baselines table written in
	                 ///< place, or the topology's track list
	RowRecord,       ///< a note row's record or its notes, which the render reads only as its clip published them
	                 ///< (model::RowPublishing)
	RowList,         ///< an insert, erase, reorder or reallocation of a clip's row list while the render walks it (a
	                 ///< kit's, a take's): an EditGuard given RowList and no hold reports RowListUnwalked
	RowListUnwalked, ///< the same edit of a row list the render plays only as its clip published it (a melodic
	                 ///< clip's rows, model::RowPublishing)
};

/// @brief Brackets one structural edit (insert, erase, reorder, reallocate, hand-over) of a model container. The host
/// decides, by its kind, whether the render must be held off for it: on the device the render preempts every other
/// context at any instruction, so a container it reads in place must not be seen half edited. Guards nest: a compound
/// edit holds one across all its steps.
class EditGuard {
public:
	/// @param kind  What is edited.
	/// @param holds For a row list (ModelEdit::RowList): whether the render walks it, so the edit holds it off. Any
	///              other kind holds as its own rule says.
	explicit EditGuard(ModelEdit kind = ModelEdit::Nodes, bool holds = true) noexcept
	    : EditGuard(kind == ModelEdit::RowList && !holds ? ModelEdit::RowListUnwalked : kind, Reported{}) {}
	~EditGuard() { deluge_model_edit_exit(entered_); }
	EditGuard(const EditGuard&) = delete;
	EditGuard& operator=(const EditGuard&) = delete;

private:
	struct Reported {};
	EditGuard(ModelEdit kind, Reported /*tag*/) noexcept : entered_(deluge_model_edit_enter(std::to_underlying(kind))) {
		deluge_model_note_structural_edit(std::to_underlying(kind));
	}
	bool entered_;
};

} // namespace deluge::project
