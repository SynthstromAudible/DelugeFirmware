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

#include "processing/players/set_kind.h"

import std.compat;

class Drum;
class InstrumentClip;
class MIDIInstrument;
class Song;

namespace deluge::bridge {
struct LaneTarget;
}

namespace deluge::players {

/// @brief A value of a set no player plays changed from @p old_value to @p new_value: its reactions, made by the code a
///        player's sink runs (Sound::reactToValueChange, ccReaction, expressionReaction), behind the gates the
///        managers' notifies kept (the clip active on its output; a MIDI output active in the arrangement).
/// @param automated Whether the param is automated now.
void reactUnplayed(const bridge::LaneTarget& lane, SetKind kind, int32_t key, int32_t old_value, int32_t new_value,
                   bool automated);

/// @brief A CC's change sent through @p instrument while its output plays in @p song's arrangement.
void ccReaction(Song& song, MIDIInstrument& instrument, int32_t key, int32_t old_value, int32_t new_value);

/// @brief The row a row's set reacts for: a kit row's drum, else a melodic row's note.
struct RowTarget {
	Drum* drum;
	int16_t y;
};

/// @brief An expression dimension's change told to its receiver: @p row's drum, or @p clip's instrument (a row's
///        per-note event, or, none, the clip's mono event).
void expressionReaction(InstrumentClip& clip, std::optional<RowTarget> row, int32_t key, int32_t old_value,
                        int32_t new_value);

} // namespace deluge::players
