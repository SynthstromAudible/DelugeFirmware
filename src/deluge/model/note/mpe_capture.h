#pragma once

/// @file
/// @brief MPE input played while notes are held for editing, written into those notes.
///
/// The instruments report each note-on, expression value and note-off on a clip's row here. Only a row whose held
/// notes the clip screen is editing (the knobs' step-edit region holds it) takes them: each value is written over the
/// held notes' span as it arrives, and the note-off writes the values from when the player pressed hardest about half
/// a second before letting go, so lifting a finger does not leave its last wobble behind.
///
/// The model declares these; the shell host defines them, as the held notes are the clip screen's.

#include "definitions_cxx.hpp"
#include "project/note_address.h"

#include <cstdint>
#include <span>

namespace deluge::model {

/// @return Whether any notes are held for editing (the knobs' step-edit region is open): a cheap check, ahead of
///         resolving a row's address for mpe_value().
[[nodiscard]] bool mpe_notes_held();

/// @brief A note-on on @p row: its expression values at the start, which the held notes keep as their first reading.
/// @param row    The clip's row the note plays.
/// @param values Each expression dimension's value (X, Y, pressure), as the input holds them (16 bits).
void mpe_note_on(project::NoteRowAddress row, std::span<const int16_t, kNumExpressionDimensions> values);

/// @brief An expression value arriving on @p row while its notes are held for editing: written over the held notes'
///        span, and kept as a reading for the note-off.
/// @param row       The clip's row the value plays on.
/// @param dimension The expression dimension: 0 X, 1 Y, 2 pressure.
/// @param value     The value, as the expression param stores it (32 bits).
/// @return Whether the held notes took it; false for a row they are not on, whose value the caller records as the
///         song plays.
[[nodiscard]] bool mpe_value(project::NoteRowAddress row, int32_t dimension, int32_t value);

/// @brief The note-off on @p row: the held notes take the reading from when the player pressed hardest, about half a
///        second before.
/// @param row The clip's row the note played.
void mpe_note_off(project::NoteRowAddress row);

} // namespace deluge::model
