/*
 * Copyright © 2024 Synthstrom Audible Limited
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
#include "project/note_probability.h"

import std.compat;

import deluge.music.key_change;

namespace deluge::project {

/// @brief One note as a song holds it: a decoded document's notes, and the save's projection of the engine's (rebuilt
/// from the engine's note vector at save, while the engine `Note` stays authoritative at runtime).
///
/// `iterance` is `project::Iterance`'s packed form (`Iterance::packed`, read back with `Iterance::from_packed`), the
/// form a song file stores; `probability` is the stored byte, its bit 7 kFollowPreviousProbability. A member a
/// document leaves out takes the value a new note has: one tick long, at the default velocity and lift, always played.
struct DocNote {
	int32_t pos{0};
	int32_t length{1};
	uint8_t velocity{kDefaultVelocity};
	uint8_t probability{kProbabilityValueCount};
	uint16_t iterance{0};       ///< `Iterance::packed()`; 0 is kIteranceOff
	uint8_t fill{0};            ///< FillMode::OFF
	uint8_t lift{kDefaultLift}; ///< noteOff velocity
	/// What the note remembers of the in-key note it hangs off in a scale-mode clip
	/// (music/key_change/accidentals.cppm); stored as the row's `noteAnchors`.
	music::AnchorMarker anchor{};
	bool operator==(const DocNote&) const = default;
};

} // namespace deluge::project
