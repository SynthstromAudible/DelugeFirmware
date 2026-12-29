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
/// @brief Each instrument clip's mode: whether its rows follow the song's scale. A versioned record apart from DocClip,
/// whose note rows the engine points into, so an undo step can hold the mode's versions.

#include "project/record_store.h"
#include "project/shared.h"

import std.compat;

namespace deluge::project {

/// @brief An instrument clip's mode.
struct DocClipMode {
	bool in_scale_mode{false}; ///< its rows step through the song's scale rather than every semitone
	bool operator==(const DocClipMode&) const = default;
};

/// @brief Every instrument clip's mode record, by the clip's stable id. A component of `deluge::project::Song`.
struct ClipModes {
	RecordStore<uint32_t, DocClipMode> by_id;
	/// @brief What notes a write of the store's records (RecordStore::Noted).
	using Noted = RecordStore<uint32_t, DocClipMode>::Noted;

	/// @return The clip's mode, to read, or nullptr when it has none. Valid until the record's next write.
	[[nodiscard]] const DocClipMode* find(uint32_t id) const { return by_id.find(id); }
	/// @return The clip's mode, to write: made when absent, copied while anything else holds it.
	DELUGE_UNNOTED_ENTRY [[nodiscard]] RecordWriter<DocClipMode> write(uint32_t id) {
		return by_id.write(id, by_id.installed());
	}
	/// @brief As write() above, the version it replaces noted first by @p by.
	[[nodiscard]] RecordWriter<DocClipMode> write(uint32_t id, const Noted& by) { return by_id.write(id, by); }
	/// @return The clip's mode version, shared, or none.
	[[nodiscard]] Shared<DocClipMode> version(uint32_t id) const { return by_id.version(id); }
	/// @return Whether something besides the store holds @p id's version.
	[[nodiscard]] bool held(uint32_t id) const { return by_id.held(id); }
	/// @brief The clip's mode holds @p version (none erases it).
	DELUGE_UNNOTED_ENTRY void restore(uint32_t id, Shared<DocClipMode> version) {
		by_id.restore(id, std::move(version), by_id.installed());
	}
	/// @brief As restore() above, the version it replaces noted first by @p by.
	void restore(uint32_t id, Shared<DocClipMode> version, const Noted& by) {
		by_id.restore(id, std::move(version), by);
	}
	/// @brief Drop the clip's mode (on clip destruction).
	DELUGE_UNNOTED_ENTRY void remove(uint32_t id) { by_id.erase(id, by_id.installed()); }
	/// @brief As remove() above, the version it replaces noted first by @p by.
	void remove(uint32_t id, const Noted& by) { by_id.erase(id, by); }
};

} // namespace deluge::project
