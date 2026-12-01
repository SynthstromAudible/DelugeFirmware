#pragma once

/// @file
/// @brief A clip's keyboard sidebar columns in a song file (its `columnControls` tag): which function each column
///        shows, and the clip's chord memory.

#include "project/keyboard_state.h"

class Serializer;
class Deserializer;

namespace deluge::model {

/// @brief Write @p columns inside the clip's open `columnControls` tag: `leftCol` and `rightCol` with their `type`,
/// then
///        `chordMem` with each slot up to the last filled one (none when no slot is filled).
void write_keyboard_columns(Serializer& writer, const project::KeyboardColumnsState& columns);

/// @brief Read a `columnControls` tag into @p columns. A function name the firmware does not know reads as velocity;
///        a chord memory slot past the eighth, and a note past a slot's tenth, are skipped.
void read_keyboard_columns(Deserializer& reader, project::KeyboardColumnsState& columns);

} // namespace deluge::model
