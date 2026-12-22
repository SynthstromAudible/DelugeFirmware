#pragma once
/// @file
/// @brief A new sample drum for a kit row: the model's half of the drum creator's entry, and of a kit row's
///        recording.

#include "base/error.h"
#include "model/edits/reversible_edit.h"
#include "model/edits/version_visit.h"

import std;

class InstrumentClip;
class NoteRow;
class Song;

namespace deluge::model {

/// @brief Adds a new sample drum to the kit @p clip plays and sets it on @p row, which takes the drum's default
///        params. Its name is a placeholder a loaded sample or a take replaces ("U1", "U2"…, or "TEM1"… for a
///        recording), unique among the kit's drums.
/// @param song          The song @p clip is in.
/// @param clip          A clip playing a kit.
/// @param row           One of @p clip's rows.
/// @param for_recording Whether the drum is for a take.
/// @param step          Where its row and drum land: an undo step, or a visit's held step; none files no undo step.
/// @return The error: INSUFFICIENT_RAM when the drum or its params cannot be had; nothing is changed then.
Error create_drum(Song& song, InstrumentClip& clip, NoteRow& row, bool for_recording,
                  const std::optional<edits::Landing>& step = std::nullopt);

} // namespace deluge::model
