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

#include "project/containers.h"
#include "project/doc_drum.h"
#include "project/record_store.h"
#include "project/shared.h"
#include <cstdint>
#include <utility>

namespace deluge::project {

/// @brief Per-drum structural records, owned by the persistent `project` tree and keyed by the drum's stable
/// `Drum::id`.
///
/// The drum-structure analogue of `ClipStructure`: because it is keyed by the serial id -- not by a `Drum*` or list
/// position -- it is unaffected by drum reorders. A component of `deluge::project::Song` (a single instance keyed
/// by serial id; unlike clips there is no session/serial twin, since every drum gets its id via
/// `assignMissingIds`).
struct DrumStructure {
	RecordStore<uint32_t, DocDrum> by_id;

	/// @return The drum's record, to read, or nullptr when it has none. Valid until the record's next write.
	[[nodiscard]] const DocDrum* find(uint32_t id) const { return by_id.find(id); }
	/// @return The drum's record, to write: made empty when absent, copied while anything else holds it.
	[[nodiscard]] RecordWriter<DocDrum> write(uint32_t id) { return by_id.write(id); }
	/// @return The drum's record, to write in place, or nullptr when it has none: the write is noted now (copied while
	/// anything else holds it). The pointer is valid until the record is next held or written: take it for one write.
	/// Never for the channel or the note: the drum is told of the write as it is noted, before the change, so the
	/// copies it plays them from would miss it; write() tells it once the write ends.
	[[nodiscard]] DocDrum* writable(uint32_t id) { return find(id) != nullptr ? &*by_id.write(id) : nullptr; }
	/// @return The drum's version, shared, or none.
	[[nodiscard]] Shared<DocDrum> version(uint32_t id) const { return by_id.version(id); }
	/// @return Whether something besides the store holds @p id's version.
	[[nodiscard]] bool held(uint32_t id) const { return by_id.held(id); }
	/// @brief The drum's record holds @p version (none erases it).
	void restore(uint32_t id, Shared<DocDrum> version) { by_id.restore(id, std::move(version)); }
	/// @brief Drop the drum's record (on drum destruction).
	void remove(uint32_t id) { by_id.erase(id); }
};

} // namespace deluge::project
