#pragma once

/// @file
/// @brief A note row's notes, read from its element as the firmware's reader takes them: the hex records of the
/// current form or, from a file older than community 1.3, of the lift form, then any `notes` list.

#include "project/doc_note.h"
#include "serialization/firmware_version.h"
#include "serialization/value.h"

#include <vector>

namespace deluge::project {

/// @brief The notes a note row's element holds, in the order read, each clamped and filtered as the firmware's reader
/// does: a note that starts before the previous one ends, or past the longest sequence, is dropped; a length of 0 or
/// less is 1; a velocity or lift of 0 or above 127 takes its default; a probability or fill out of range is the
/// default.
/// @param row_element The note row's element.
/// @param firmware   The firmware that wrote the file: one older than community 1.3 wrote the lift form.
/// @return The notes; none when the element holds none it can read.
[[nodiscard]] std::vector<DocNote> decode_notes(const serialization::Value& row_element,
                                                const FirmwareVersion& firmware);

} // namespace deluge::project
