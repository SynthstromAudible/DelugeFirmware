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

#include "project/iterance.h"
#include "project/note_probability.h"

import std.compat;

import deluge.music.key_change;

namespace deluge::project {

/// @brief One note of a row, as the model holds it, the engine plays it and a song stores it.
///
/// A value-initialised note is all zeros, as an inserted note starts before its writer fills it in; a document's note
/// starts from kNewNote.
struct Note {
	/// A note row's notes are its record's, which the render reads only as published (ModelEdit::RowRecord).
	static constexpr bool kRowRecordElement = true;
	int32_t pos{0};
	int32_t length{0};
	uint8_t velocity{0};
	/// The chance it plays, 0 to kProbabilityValueCount (always); bit 7 (kFollowPreviousProbability) follows the
	/// previous note's roll.
	uint8_t probability{0};
	/// Which repeats of its clip it plays.
	Iterance iterance{};
	/// Its fill condition, a FillMode.
	uint8_t fill{0};
	/// Its note-off velocity.
	uint8_t lift{0};
	/// What the note remembers of the in-key note it hangs off in a scale-mode clip, when the key cannot derive it
	/// (music/key_change/accidentals.cppm). Written by scale changes; a note moved by hand starts derived again. Saved
	/// as the row's `noteAnchors`.
	music::AnchorMarker anchor;

	bool operator==(const Note&) const = default;
};

#ifdef __arm__
static_assert(sizeof(Note) <= 24, "A note may not grow past the engine note's 24 bytes on the device");
#endif

/// A note as a new one starts when nothing says otherwise: one tick long, at the default velocity and lift, always
/// playing. A document's note takes these for the members it leaves out.
inline constexpr Note kNewNote{.length = 1,
                               .velocity = kDefaultVelocity,
                               .probability = static_cast<uint8_t>(kProbabilityValueCount),
                               .lift = kDefaultLift};

/// @return kNewNote at @p pos, @p length long, at @p velocity: a whole note, as an inserted note needs before it plays.
[[nodiscard]] constexpr Note new_note(int32_t pos, int32_t length, uint8_t velocity) noexcept {
	Note note = kNewNote;
	note.pos = pos;
	note.length = length;
	note.velocity = velocity;
	return note;
}

/// @return Whether @p note plays the whole of a row @p effective_length long, from its start.
[[nodiscard]] constexpr bool is_drone(const Note& note, int32_t effective_length) noexcept {
	return note.pos == 0 && note.length == effective_length;
}

} // namespace deluge::project
