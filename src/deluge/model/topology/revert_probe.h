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

/// Host-only probes of an undo's publication: lanes and topology are published once its walk is whole, never part-way
/// through it, and before the playback mode re-reads the song.
namespace deluge::model::revert_probe {

#ifdef DELUGE_HOST
namespace detail {
inline bool walking = false;                ///< An undo or redo is walking its records.
inline int32_t publishes_mid_revert = 0;    ///< Publishes made while one was.
inline int32_t stale_at_reversion_done = 0; ///< Undos that reached the playback mode's re-read with stale topology.
} // namespace detail

/// @brief Marks an undo's walk over its records, for as long as it lives.
class Walk {
public:
	Walk() noexcept { detail::walking = true; }
	~Walk() { detail::walking = false; }
	Walk(const Walk&) = delete;
	Walk& operator=(const Walk&) = delete;
};

/// @brief [interaction] Counts a publish of lanes or topology made while an undo is walking its records.
inline void note_publish() noexcept {
	if (detail::walking) {
		detail::publishes_mid_revert++;
	}
}

/// @brief [interaction] Counts an undo whose published topology is not current when the playback mode re-reads it.
/// @param current Whether the published topology is the records' current generation.
inline void note_reversion_done(bool current) noexcept {
	if (!current) {
		detail::stale_at_reversion_done++;
	}
}

/// @return How many publishes were made while an undo was walking its records.
[[nodiscard]] inline int32_t publishes_mid_revert() noexcept {
	return detail::publishes_mid_revert;
}

/// @return How many undos reached the playback mode's re-read with stale topology.
[[nodiscard]] inline int32_t stale_at_reversion_done() noexcept {
	return detail::stale_at_reversion_done;
}
#endif

} // namespace deluge::model::revert_probe
