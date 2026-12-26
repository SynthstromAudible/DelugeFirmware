#pragma once

/// @file
/// @brief Live recording's note writes: a note recorded at its start and its end, each a frame of the take's whose
///        version pairs its step holds.

#include "model/edits/edit.h"
#include "model/edits/reversible_edit.h"
#include "model/note/note_row.h"

import std.compat;

class InstrumentClip;
class ModelStackWithNoteRow;
class Song;

namespace deluge::edits {

/// @brief The note add a live note-on makes (record_note_on()).
/// @return The distance from the note added to the next, or 0 when the add was refused.
int32_t write_recorded_note_on(NoteRow& row, ModelStackWithNoteRow* stack, int32_t pos, uint8_t velocity,
                               bool reversed);

/// @brief The end a live note-off writes (record_note_end()): a reversed take's wrap moves the note under one
///        structural section.
void write_recorded_note_end(NoteRow& row, const RecordedNoteEnd& end, uint8_t lift);

/// @brief [interaction] A note recorded live at @p pos on @p row of @p clip (the engine has decided the place:
/// quantized,
///        the take's end), written in a frame of the take's (record_take_writes) held by its pass's RECORD step; on a
///        row undo cannot name, or with no step to be had (an arrangement take), written unrecorded.
/// @param reversed Whether the clip plays reversed: the note goes in as a reversed take writes it.
/// @return The distance from the note added to the next, or 0 when the add was refused.
int32_t record_note_on(::Song& song, ::InstrumentClip& clip, NoteRow& row, int32_t pos, uint8_t velocity,
                       bool reversed);

/// @brief [interaction] A live note ended on @p row of @p clip: @p end (the engine's decision) written, its lift
///        @p lift, as record_note_on() writes a note.
void record_note_end(::Song& song, ::InstrumentClip& clip, NoteRow& row, const RecordedNoteEnd& end, uint8_t lift);

} // namespace deluge::edits
