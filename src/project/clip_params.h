/*
 * Copyright © 2016-2023 Synthstrom Audible Limited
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

#include "project/param_automation.h" // DocParamManager
#include "project/param_store_map.h"
#include "project/record_store.h"
#include "project/shared.h"

import std.compat;

namespace deluge::project {

/// @brief Per-clip automation node storage, owned by the persistent `project` tree and keyed by the clip's stable
/// `Clip::id`.
///
/// This makes a clip's params tree-resident and id-addressable (`Song::resolveParam` with a `Clip` owner). Because it
/// is keyed by the serial id, not by a `Clip*` or array index, it is unaffected by clip reorders and by the engine
/// moving its cursor-holder (the nodes stay here, resolved by id). Each clip's manager is a record (param_store_map.h):
/// a write goes through write() or writable(), which copy it first while an undo step holds it. A component of
/// `deluge::project::Song`.
struct ClipParams {
	ParamStoreMap<uint32_t> by_id;
	/// @brief What notes a write of the store's records (RecordStore::Noted).
	using Noted = ParamStoreMap<uint32_t>::Noted;

	/// @return The clip's manager, to read, or nullptr when the clip has none. Valid until its next write.
	[[nodiscard]] const DocParamManager* find(uint32_t id) const { return by_id.find(id); }
	/// @return The clip's manager, to write (copied first while anything else holds it), or nullptr when the clip has
	/// none.
	DELUGE_UNNOTED_ENTRY [[nodiscard]] DocParamManager* writable(uint32_t id) {
		return by_id.writable(id, by_id.installed());
	}
	/// @brief As writable() above, the version it replaces noted first by @p by.
	[[nodiscard]] DocParamManager* writable(uint32_t id, const Noted& by) { return by_id.writable(id, by); }
	/// @return The clip's manager, to write: an empty one made when the clip has none.
	DELUGE_UNNOTED_ENTRY [[nodiscard]] DocParamManager& write(uint32_t id) {
		return *by_id.write(id, by_id.installed());
	}
	/// @brief As write() above, the version it replaces noted first by @p by.
	[[nodiscard]] DocParamManager& write(uint32_t id, const Noted& by) { return *by_id.write(id, by); }
	/// @brief The clip's manager becomes @p manager.
	DELUGE_UNNOTED_ENTRY void put(uint32_t id, DocParamManager manager) {
		by_id.restore(id, Shared<DocParamManager>::make(std::move(manager)), by_id.installed());
	}
	/// @brief As put() above, the version it replaces noted first by @p by.
	void put(uint32_t id, DocParamManager manager, const Noted& by) {
		by_id.restore(id, Shared<DocParamManager>::make(std::move(manager)), by);
	}
	/// @brief Drop the clip's manager (on clip destruction).
	DELUGE_UNNOTED_ENTRY void remove(uint32_t id) { by_id.erase(id, by_id.installed()); }
	/// @brief As remove() above, the version it replaces noted first by @p by.
	void remove(uint32_t id, const Noted& by) { by_id.erase(id, by); }

	/// @brief Whether @p a and @p b give each clip the same manager, whichever versions hold them.
	friend bool operator==(const ClipParams& a, const ClipParams& b) { return same_managers(a.by_id, b.by_id); }
};

} // namespace deluge::project
