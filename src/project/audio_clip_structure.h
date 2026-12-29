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

#include "project/doc_audio_clip.h"
#include "project/record_store.h"
#include "project/shared.h"
import std.compat;

namespace deluge::project {

/// @brief Every audio clip's descriptor record, by the clip's stable `Clip::id`: a versioned record, so an undo step
/// holds the clip's sample (its file, window, pitch and direction) and its settings as they were.
///
/// The audio-descriptor analogue of `ClipStructure`, held separately from it (DocClip is shared with InstrumentClip,
/// and the engine's note rows point into it; DocAudioClip is AudioClip-only and plain values). Keyed by the serial id,
/// not a `Clip*` or array index, so it is unaffected by clip reorders.
struct AudioClipStructure {
	RecordStore<uint32_t, DocAudioClip> by_id;
	/// @brief What notes a write of the store's records (RecordStore::Noted).
	using Noted = RecordStore<uint32_t, DocAudioClip>::Noted;

	/// @return The clip's record, to read, or nullptr when it has none. Valid until the record's next write.
	[[nodiscard]] const DocAudioClip* find(uint32_t id) const { return by_id.find(id); }
	/// @return The clip's record, to write: made when absent, copied while anything else holds it.
	DELUGE_UNNOTED_ENTRY [[nodiscard]] RecordWriter<DocAudioClip> write(uint32_t id) {
		return by_id.write(id, by_id.installed());
	}
	/// @brief As write() above, the version it replaces noted first by @p by.
	[[nodiscard]] RecordWriter<DocAudioClip> write(uint32_t id, const Noted& by) { return by_id.write(id, by); }
	/// @return The clip's record version, shared, or none.
	[[nodiscard]] Shared<DocAudioClip> version(uint32_t id) const { return by_id.version(id); }
	/// @return Whether something besides the store holds @p id's version.
	[[nodiscard]] bool held(uint32_t id) const { return by_id.held(id); }
	/// @brief The clip's record holds @p version (none erases it).
	DELUGE_UNNOTED_ENTRY void restore(uint32_t id, Shared<DocAudioClip> version) {
		by_id.restore(id, std::move(version), by_id.installed());
	}
	/// @brief As restore() above, the version it replaces noted first by @p by.
	void restore(uint32_t id, Shared<DocAudioClip> version, const Noted& by) {
		by_id.restore(id, std::move(version), by);
	}
	/// @brief Drop the clip's record (on clip destruction).
	DELUGE_UNNOTED_ENTRY void remove(uint32_t id) { by_id.erase(id, by_id.installed()); }
	/// @brief As remove() above, the version it replaces noted first by @p by.
	void remove(uint32_t id, const Noted& by) { by_id.erase(id, by); }
};

} // namespace deluge::project
