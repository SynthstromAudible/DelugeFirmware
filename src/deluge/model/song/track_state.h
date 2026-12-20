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

#include "project/doc_output.h"

import std.compat;

class Output;
class Song;

namespace deluge::model {

/// @brief What of an output is its track's rather than its instrument's, and goes with the track when the instrument is
///        replaced: its colour, its arranger flags, Track Link, and an instrument's default velocity. (The MIDI input
///        and the learned knobs go with the mapping table's hand-over.)
struct TrackState {
	int16_t colour{0};
	project::ArrangementFlags arrangement{};
	bool track_link{false};
	std::optional<uint8_t> default_velocity; ///< An instrument's; none for an audio output.
};

/// @brief [interaction] Takes the track's state from @p from (listed, in the pool, or between the two mid-replace): its
///        record keeps none of it
///        (colour 0, the flags off, no link; its default velocity stays its own) and its fields with it. An
///        output with no record yet (a song being read) gives up its fields instead.
/// @return The state taken.
[[nodiscard]] TrackState take_track_state(::Song& song, Output& from);

/// @brief [interaction] Gives @p to the track's state @p state: its record and its fields take
///        it; an output with no record yet takes it into its fields.
void give_track_state(::Song& song, Output& to, const TrackState& state);

} // namespace deluge::model
