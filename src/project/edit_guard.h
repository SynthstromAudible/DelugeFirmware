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
/// @param file The source file that opened the edit (__builtin_FILE() at the guard): a record edit's hold is timed
///             under it and @p line; any other kind's site is ignored. The device keeps no site, so takes neither.
/// @param line The source line that opened it.
/// @return Whether it excluded, and so must be exited.
#ifdef DELUGE_HOST
extern "C" bool deluge_model_edit_enter(uint8_t kind, const char* file, uint32_t line) noexcept;
#else
extern "C" bool deluge_model_edit_enter(uint8_t kind) noexcept;
#endif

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
	LaneNodes,       ///< one op on an automation lane's node vector
	Records,         ///< a record store's map (the owners' records, the baselines tables), a baselines table written in
	                 ///< place, or the topology's track list
	RowRecord,       ///< a note row's record or its notes, which the render reads only as its clip published them
	                 ///< (model::RowPublishing)
	Settings,        ///< the song's settings record, which the render reads only as the batch published it
	                 ///< (model/song/settings_publication.h)
	ClipRecord,      ///< a clip's fields or an audio clip's record (its version swapped, or its store's map), which the
	                 ///< render reads only as the clip's view (model/clip/clip_view.h); held until W4 moves the
	                 ///< render's own writes of them off it
	RowList,         ///< an insert, erase, reorder or reallocation of a clip's row list while the render walks it (a
	                 ///< kit's, a take's): an EditGuard given RowList and no hold reports RowListUnwalked
	RowListUnwalked, ///< the same edit of a row list the render plays only as its clip published it (a melodic
	                 ///< clip's rows, model::RowPublishing)
};

/// @brief Brackets one structural edit (insert, erase, reorder, reallocate, hand-over) of a model container. The host
/// decides, by its kind, whether the render must be held off for it: on the device the render preempts every other
/// context at any instruction, so a container it reads in place must not be seen half edited. Guards nest: a compound
/// edit holds one across all its steps. A record edit's hold is timed, on the host under the source line that opened
/// it.
class EditGuard {
public:
	// The site is the caller's file and line (__builtin_FILE and __builtin_LINE: std::source_location's per-site
	// record would also keep the enclosing function's name), and on the host only: the device image's SRAM spares
	// neither the file names nor the arguments at every guard. Which kinds are timed under it, the host decides.
	/// @param kind  What is edited.
	/// @param holds For a row list (ModelEdit::RowList): whether the render walks it, so the edit holds it off. Any
	///              other kind holds as its own rule says.
#ifdef DELUGE_HOST
	explicit EditGuard(ModelEdit kind = ModelEdit::Nodes, bool holds = true, const char* file = __builtin_FILE(),
	                   uint32_t line = __builtin_LINE()) noexcept
	    : entered_(deluge_model_edit_enter(std::to_underlying(reported(kind, holds)), file, line)) {
		deluge_model_note_structural_edit(std::to_underlying(reported(kind, holds)));
	}
#else
	explicit EditGuard(ModelEdit kind = ModelEdit::Nodes, bool holds = true) noexcept
	    : entered_(deluge_model_edit_enter(std::to_underlying(reported(kind, holds)))) {
		deluge_model_note_structural_edit(std::to_underlying(reported(kind, holds)));
	}
#endif
	~EditGuard() { deluge_model_edit_exit(entered_); }
	EditGuard(const EditGuard&) = delete;
	EditGuard& operator=(const EditGuard&) = delete;

private:
	/// The kind an edit of @p kind reports: a row list's edit the render does not walk (@p holds false) is unwalked.
	static constexpr ModelEdit reported(ModelEdit kind, bool holds) noexcept {
		return kind == ModelEdit::RowList && !holds ? ModelEdit::RowListUnwalked : kind;
	}
	bool entered_;
};

} // namespace deluge::project
