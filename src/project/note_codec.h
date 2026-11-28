#pragma once

/// @file
/// @brief A note row's notes, read from its element as the firmware's reader takes them: the hex records of the
/// current form or, from a file older than community 1.3, of the lift form, then any `notes` list.

#include "project/doc_note.h"
#include "serialization/firmware_version.h"
#include "serialization/value.h"

#include <vector>

namespace deluge::project {

/// @brief The notes a note row's element holds, in the order read: the hex records, then the oldest form's `notes`
/// list, which follows them.
///
/// Every note is held as normalise_notes leaves it. A list note also takes the defaults it lacks, its velocity clamped
/// to 1..127 and its pos raised to the end of the note before.
/// @param row_element The note row's element.
/// @param firmware    The firmware that wrote the file: one older than community 1.3 wrote the lift form.
/// @return The notes; none when the element holds none it can read.
[[nodiscard]] std::vector<DocNote> decode_notes(const serialization::Value& row_element,
                                                const FirmwareVersion& firmware);

/// @brief Make @p notes a row the firmware can play, as its reader makes one: each note's lift and velocity of 0 or
/// above 127 take their defaults, a length below 1 is 1, a probability past its range (or 20 with the follow-previous
/// flag) is 20, an iterance no cycle names is off, a fill past its modes is off; then a note that starts before the
/// previous one ends, or that would end past the longest sequence, is dropped.
/// @param notes The notes, in row order; normalised in place.
void normalise_notes(std::vector<DocNote>& notes);

} // namespace deluge::project
