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

import deluge.instruments.classic.audio.engine_table;
#include "instruments/classic/composed_state.h"

import deluge.instruments.classic.state;

namespace deluge::instruments::classic {

/// @brief The Deluge instrument's settings for one sound, everything about it that is not a param: what it plays, and
/// what it keeps of what it does not play for a switch back. A default state is a new synth's, but for the two effect
/// settings that follow the song (with_song_defaults).
struct SoundState {
	ComposedState plays;
	Recall recall;

	/// @brief The heap the state holds beyond its own bytes: its oscillators' and its recall's ranges, which an undo
	///        step holding a version of it counts.
	[[nodiscard]] std::size_t heap_bytes() const noexcept {
		std::size_t bytes = 0;
		if (const state::DualSourceState* oscillators = audio::engine_table::oscillators_of(plays.engine)) {
			for (const state::SlotState& slot : oscillators->slots) {
				bytes += state::heap_bytes(slot);
			}
		}
		for (const SlotMemory& slot : recall.slots) {
			bytes += state::heap_bytes(slot.ranges) + (slot.parked ? state::heap_bytes(*slot.parked) : 0);
		}
		return bytes;
	}

	bool operator==(const SoundState&) const = default;
};

} // namespace deluge::instruments::classic
