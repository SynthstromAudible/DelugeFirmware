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
/// made again, or moved, is the one it reads; a write looks its manager up each time, so that it never writes a version
/// an undo step or a copy of the store shares. The song and owner are fixed for the handle's life (a holder names
/// another owner with a new handle), so what it kept is theirs.
struct ParamStoreHandle {
	project::Song* const model{};
	const std::variant<ParamOwnerKey, SongMaster> owner;

	/// @brief [interaction] The owner's param manager in the model, to read, or nullptr when the model holds none. On
	///        the render a fault: counted, and nullptr. Valid until the manager's next write.
	[[nodiscard]] const project::DocParamManager* find() const;
	/// @brief [interaction] The owner's param manager, to write: copied first while an undo step holds it, its write
	///        noted for the capture (record_store.h); nullptr when the model holds none (none is made). On the render a
	///        fault, and nullptr. Valid until the manager is next written or restored: take it again for each write.
	[[nodiscard]] project::DocParamManager* write() const;

	/// @brief [interaction] The manager's store for a @p kind collection (storeFor), to read, or nullptr when the
	///        manager or the store is absent.
	[[nodiscard]] const project::DocParamSet* set(plugin::ParamKind kind) const;
	/// @brief [interaction] The manager's cable depth lanes, to read, or nullptr.
	[[nodiscard]] const std::vector<project::DocCableDepth>* cableDepths() const;
	/// @brief [interaction] The manager's cable list, to read, or nullptr.
	[[nodiscard]] const std::vector<project::DocCable>* cables() const;
	/// @brief [interaction] The manager's CC lanes, to read, or nullptr.
	[[nodiscard]] const std::vector<project::DocMidiParam>* midiParams() const;

	/// @brief [interaction] As set(), to write (write()).
	[[nodiscard]] project::DocParamSet* write_set(plugin::ParamKind kind) const;
	/// @brief [interaction] The manager's store for a @p kind collection of @p params params, to write, made with the
	///        manager where the model holds neither (the entry a restore dropped is made again, empty): never a store
	///        apart from the model. On the render a fault, and nullptr.
	[[nodiscard]] project::DocParamSet* make_set(plugin::ParamKind kind, std::size_t params) const;
	/// @brief [interaction] As cableDepths(), to write (write()).
	[[nodiscard]] std::vector<project::DocCableDepth>* write_cable_depths() const;
	/// @brief [interaction] As cables(), to write (write()).
	[[nodiscard]] std::vector<project::DocCable>* write_cables() const;
	/// @brief [interaction] As midiParams(), to write (write()).
	[[nodiscard]] std::vector<project::DocMidiParam>* write_midi_params() const;

	/// @brief Two handles are equal when they name the same owner in the same model.
	bool operator==(const ParamStoreHandle& other) const { return model == other.model && owner == other.owner; }

	/// The manager the last read on the interaction tier found, kept while the stamp of the store it searched holds: a
	/// manager made, erased, restored or copied by a write since renews the stamp, and the next read looks again.
	struct Found {
		const project::DocParamManager* slot{nullptr};
		uint32_t stamp{0};
		bool held{false};
	};
	mutable Found found{};
};

} // namespace deluge::bridge
