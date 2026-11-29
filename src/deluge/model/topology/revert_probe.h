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
/// @brief What the probes have seen: whether an undo is walking its records, and the two counts.
class Counts {
public:
	/// @brief Marks the start or end of an undo's walk.
	void set_walking(bool walking) noexcept { walking_ = walking; }

	/// @brief Counts a publish, if an undo is walking its records.
	void publish() noexcept {
		if (walking_) {
			publishes_mid_revert_++;
		}
	}

	/// @brief Counts an undo whose topology was stale when the playback mode re-read the song.
	void stale_reversion() noexcept { stale_at_reversion_done_++; }

	/// @return How many publishes were made while an undo was walking its records.
	[[nodiscard]] int32_t publishes_mid_revert() const noexcept { return publishes_mid_revert_; }

	/// @return How many undos reached the playback mode's re-read with stale topology.
	[[nodiscard]] int32_t stale_at_reversion_done() const noexcept { return stale_at_reversion_done_; }

private:
	bool walking_ = false;
	int32_t publishes_mid_revert_ = 0;
	int32_t stale_at_reversion_done_ = 0;
};

/// @return The probes' one set of counts.
[[nodiscard]] inline Counts& counts() noexcept {
	static constinit Counts instance;
	return instance;
}

/// @brief Marks an undo's walk over its records, for as long as it lives.
class Walk {
public:
	Walk() noexcept { counts().set_walking(true); }
	~Walk() { counts().set_walking(false); }
	Walk(const Walk&) = delete;
	Walk& operator=(const Walk&) = delete;
};

/// @brief [interaction] Counts a publish of lanes or topology made while an undo is walking its records.
inline void note_publish() noexcept {
	counts().publish();
}

/// @brief [interaction] Counts an undo whose published topology is not current when the playback mode re-reads it.
/// @param current Whether the published topology is the records' current generation.
inline void note_reversion_done(bool current) noexcept {
	if (!current) {
		counts().stale_reversion();
	}
}

/// @return How many publishes were made while an undo was walking its records.
[[nodiscard]] inline int32_t publishes_mid_revert() noexcept {
	return counts().publishes_mid_revert();
}

/// @return How many undos reached the playback mode's re-read with stale topology.
[[nodiscard]] inline int32_t stale_at_reversion_done() noexcept {
	return counts().stale_at_reversion_done();
}
#endif

} // namespace deluge::model::revert_probe
