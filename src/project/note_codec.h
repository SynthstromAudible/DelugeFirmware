#pragma once

/// @file
/// @brief A note row's notes, read from its element as the firmware's reader takes them: the hex records of the
/// current form or, from a file older than community 1.3, of the lift form, then any `notes` list.

#include "project/note.h"
#include "project/note_sequence.h"

import std.compat;
import deluge.serialization.version;
import deluge.serialization.value;

namespace deluge::project {

/// @brief The notes a note row's element holds, in the order read: the hex records, then the oldest form's `notes`
/// list, which follows them.
///
/// Every note is held as normalise_notes leaves it. A list note also takes the defaults it lacks, its velocity clamped
/// to 1..127 and its pos raised to the end of the note before.
/// @param row_element The note row's element.
/// @param firmware    The firmware that wrote the file: one older than community 1.3 wrote the lift form.
/// @return The notes; none when the element holds none it can read.
[[nodiscard]] std::vector<Note> decode_notes(const serialization::Value& row_element,
                                             const serialization::version::FirmwareVersion& firmware);

/// @brief Make @p notes a row the firmware can play, as its reader makes one: each note's lift and velocity of 0 or
/// above 127 take their defaults, a length below 1 is 1, a probability past its range (or 20 with the follow-previous
/// flag) is 20, an iterance no cycle names is off, a fill past its modes is off; then a note that starts before the
/// previous one ends, or that would end past the longest sequence, is dropped.
/// @param notes The notes, in row order; normalised in place.
void normalise_notes(std::vector<Note>& notes);
/// @brief normalise_notes on a row's sequence. May throw the host's out-of-memory exception, leaving it as it was.
void normalise_notes(NoteSequence& notes);

/// @brief A fingerprint of a row's notes: it changes when a note is added, removed, moved, or has any of its values
/// changed. A row's kept main keys that point at its notes (main_keys.h) are dropped when it changes.
/// @param notes The notes, in row order.
/// @return The fingerprint.
[[nodiscard]] uint32_t notes_fingerprint(std::span<const Note> notes) noexcept;
/// @brief notes_fingerprint of a row's sequence.
[[nodiscard]] uint32_t notes_fingerprint(const NoteSequence& notes) noexcept;

/// @brief notes_fingerprint built one note at a time, for notes held in another form: start it with the count, add each
/// note in row order.
class NotesFingerprint {
public:
	/// @param count The number of notes that will be added.
	explicit NotesFingerprint(size_t count) noexcept { mix(static_cast<uint32_t>(count)); }
	/// @brief Add the next note.
	void add(const Note& note) noexcept {
		mix(static_cast<uint32_t>(note.pos));
		mix(static_cast<uint32_t>(note.length));
		mix(note.velocity | (note.probability << 8) | (note.fill << 16) | (note.lift << 24));
		mix(note.iterance.packed());
	}
	/// @return The fingerprint of the notes added.
	[[nodiscard]] uint32_t value() const noexcept { return hash_; }

private:
	void mix(uint32_t word) noexcept { // FNV-1a over the word's bytes
		for (int32_t shift = 0; shift < 32; shift += 8) {
			hash_ = (hash_ ^ ((word >> shift) & 0xFFU)) * 16777619U;
		}
	}
	uint32_t hash_{2166136261U};
};

} // namespace deluge::project
