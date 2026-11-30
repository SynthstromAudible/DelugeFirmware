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

#include <cstdint>

class Song;

namespace deluge::harness {

/// @brief What rebuilding a song's drums did.
struct DrumRebuildCounts {
	int32_t rebuilt{0}; ///< drums replaced by one built from their record
	int32_t failed{0};  ///< drums whose build failed (left removed)
};

/// @brief Replace every drum of every kit in @p song with one built from its record (model::build_drum), as a
/// reconciler would: the rows that played it let it go (their params backed up under its id), it is removed and
/// retired, its record and the song's mappings are kept as they were, the new drum joins the kit at the end (so, done
/// in list order, the order holds) and the rows take it back. Its samples are loaded; what its arp generated, and the
/// kit's selection, come back from the records. Call on the interaction tier, with nothing playing.
/// @param song The song.
/// @return The counts.
DrumRebuildCounts rebuild_every_drum(::Song& song);

} // namespace deluge::harness
