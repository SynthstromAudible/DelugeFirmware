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

import std.compat;

class InstrumentClip;
class Song;

/// An arrangement take's repeats, written ahead of the render. As the take passes its loop end it grows by one repeat
/// of its source: the drain keeps that repeat's notes appended past each row's length
/// (deluge::modulation::keepNoteRepeatsAhead()), and the render, at the loop end, only grows the length into them.
namespace deluge::channel {

/// @brief [interaction] Keep the next repeat ahead on each row of each take recording into @p song's arrangement:
///        appended once, appended again when its source changed, and the next one once the render played into it.
void top_up_take_repeats(Song& song);

/// @brief [interaction] Take back the repeats @p take holds ahead, each row's length the render grew it to landed in
/// its
///        record first: before its end is quantized, and when it stops.
void take_back_repeats(InstrumentClip& take);

/// @brief [interaction] or [render] A take's row now holds a repeat ahead: the next walk looks at it.
void note_repeat_held();

/// @brief [render] A take reached a loop end with its next repeat not ahead: that repeat plays no notes.
void note_take_repeat_late();

/// @return The loop ends the render reached with no repeat ahead, since boot.
uint32_t take_repeats_late();

} // namespace deluge::channel
