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
/// @param file The source file that opened a record edit (std::source_location::file_name()), the site its hold is
///             timed under; null for any other edit, and in a build that times no hold.
/// @param line The source line that opened it.
/// @return Whether it excluded, and so must be exited.
extern "C" bool deluge_model_edit_enter(uint8_t kind, const char* file, uint32_t line) noexcept;

/// @brief End an edit begun by deluge_model_edit_enter, and its exclusion if @p entered.
extern "C" void deluge_model_edit_exit(bool entered) noexcept;

/// @brief How many edits begun by deluge_model_edit_enter the calling context is inside, whether or not they excluded
/// the render; supplied by the host at link time.
extern "C" int32_t deluge_model_edit_depth() noexcept;

/// @brief How many edits begun by deluge_model_edit_enter excluded the render, since boot: a count kept where
/// ALPHA_OR_BETA_VERSION or the host build is, 0 elsewhere; supplied by the host at link time.
extern "C" uint32_t deluge_model_edits_held() noexcept;

/// @brief Report one structural edit to the host's probe, which counts any made while the render could read the
/// container mid-edit; supplied by the host at link time.
/// @param kind What was edited: a deluge::project::ModelEdit.
extern "C" void deluge_model_note_structural_edit(uint8_t kind) noexcept;

namespace deluge::project {

/// @brief What a structural edit was made to, for the host's probe.
enum class ModelEdit : uint8_t {
	Nodes,        ///< one op on an OrderedPosVector the render walks (notes, note rows), or a record's version swap
	ParamStore,   ///< a param manager's store, which the render reads only as published: the clip and backed-param
	              ///< maps, a manager's sets, cables and lanes
	NodeKernel,   ///< a compound automation-node edit (a param_edit.h kernel): its node ops and the index arithmetic
	              ///< between them
	NodesAtIndex, ///< an insert or erase at an index on an automation node vector: the index was worked out before
	              ///< the op, so the op belongs inside a compound edit (NodeKernel) that spans both
	LaneNodes,    ///< one op on an automation lane's node vector
	Records,      ///< a record store's map (the owners' records, the baselines tables), a baselines table written in
	              ///< place, or the topology's track list
	RowRecord,    ///< a note row's record or its notes, which the render reads only as its clip published them
	              ///< (model::RowPublishing)
};

/// @brief Brackets one structural edit (insert, erase, reorder, reallocate, hand-over) of a model container. The host
/// decides, by its kind, whether the render must be held off for it: on the device the render preempts every other
/// context at any instruction, so a container it reads in place must not be seen half edited. Guards nest: a compound
/// edit holds one across all its steps. A record edit's hold is timed under the source line that opened it.
class EditGuard {
public:
	explicit EditGuard(ModelEdit kind = ModelEdit::Nodes,
	                   std::source_location where = std::source_location::current()) noexcept
	    : entered_(deluge_model_edit_enter(std::to_underlying(kind), siteFile(kind, where), where.line())) {
		deluge_model_note_structural_edit(std::to_underlying(kind));
	}
	~EditGuard() { deluge_model_edit_exit(entered_); }
	EditGuard(const EditGuard&) = delete;
	EditGuard& operator=(const EditGuard&) = delete;

private:
	/// The file a record edit is timed under: none for another kind, and none in a release build, which times no hold.
	static constexpr const char* siteFile(ModelEdit kind, const std::source_location& where) noexcept {
#if !defined(ALPHA_OR_BETA_VERSION) || ALPHA_OR_BETA_VERSION || defined(DELUGE_HOST)
		return kind == ModelEdit::Records ? where.file_name() : nullptr;
#else
		(void)kind;
		(void)where;
		return nullptr;
#endif
	}

	bool entered_;
};

} // namespace deluge::project
