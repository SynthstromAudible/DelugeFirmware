/*
 * Copyright © 2014-2026 Synthstrom Audible Limited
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

#include "music/western/note_names.h"

#include <array>
#include <cstdint>

// The note-name tables are music's (music/western/note_names.h), laid out by pitch class under the names the app's
// callers index. They are apart from lookuptables.h, whose DSP tables the synth reads, so that the synth does not reach
// the music library.
inline constexpr std::array<char, 12> noteCodeToNoteLetter = [] {
	std::array<char, 12> letters{};
	for (int32_t pitchClass = 0; pitchClass < 12; pitchClass++) {
		letters[pitchClass] = deluge::music::western::note_letter(pitchClass, true);
	}
	return letters;
}();
inline constexpr std::array<char, 12> noteCodeToNoteLetterFlats = [] {
	std::array<char, 12> letters{};
	for (int32_t pitchClass = 0; pitchClass < 12; pitchClass++) {
		letters[pitchClass] = deluge::music::western::note_letter(pitchClass, false);
	}
	return letters;
}();
inline constexpr std::array<bool, 12> noteCodeIsSharp = [] {
	std::array<bool, 12> black{};
	for (int32_t pitchClass = 0; pitchClass < 12; pitchClass++) {
		black[pitchClass] = deluge::music::western::is_accidental(pitchClass);
	}
	return black;
}();
