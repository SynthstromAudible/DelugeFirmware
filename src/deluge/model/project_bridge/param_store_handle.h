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

#include "model/project_bridge/param_tree.h"
#include "plugin/types/param_kind.h"
import std.compat;

namespace deluge::project {
struct DocParamSet;
struct DocCableDepth;
struct DocCable;
struct DocMidiParam;
} // namespace deluge::project

namespace deluge::bridge {

/// @brief The song's own params: its master store, which no tree key names.
struct SongMaster {
	bool operator==(const SongMaster&) const = default;
};

/// @brief Where a runtime param collection's lanes are in the model: a song and the owner of a tree slot in it (or the
/// song's master store), found on the interaction tier alone: the render reads the stores' lanes from what is published
/// to it. The handle keeps the slot it found while the map it searched holds the same entries, so a slot erased and
/// made again, or moved, is the one it reads. The song and owner are fixed for the handle's life (a holder names
/// another owner with a new handle), so what it kept is theirs.
struct ParamStoreHandle {
	project::Song* const model{};
	const std::variant<ParamOwnerKey, SongMaster> owner;

	/// @brief [interaction] The owner's param manager in the model, or nullptr when the model holds none. On the render
	///        a fault: counted, and nullptr.
	[[nodiscard]] project::DocParamManager* manager() const;
	/// @brief [interaction] The manager's store for a @p kind collection (storeFor), or nullptr when the manager or the
	///        store is absent.
	[[nodiscard]] project::DocParamSet* set(plugin::ParamKind kind) const;
	/// @brief [interaction] The manager's cable depth lanes, or nullptr.
	[[nodiscard]] std::vector<project::DocCableDepth>* cableDepths() const;
	/// @brief [interaction] The manager's cable list, or nullptr.
	[[nodiscard]] std::vector<project::DocCable>* cables() const;
	/// @brief [interaction] The manager's CC lanes, or nullptr.
	[[nodiscard]] std::vector<project::DocMidiParam>* midiParams() const;

	/// @brief Two handles are equal when they name the same owner in the same model.
	bool operator==(const ParamStoreHandle& other) const { return model == other.model && owner == other.owner; }

	/// The slot the last lookup on the interaction tier found, kept while the stamp of the map it searched holds: a
	/// slot made or erased since renews the stamp, and the next use looks again.
	struct Found {
		project::DocParamManager* slot{nullptr};
		uint32_t stamp{0};
		bool held{false};
	};
	mutable Found found{};
};

} // namespace deluge::bridge
