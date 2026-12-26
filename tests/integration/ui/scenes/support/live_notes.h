#pragma once

/// @file
/// @brief Live notes as a take records them: a note-on and a note end written as recordNoteOn and recordNoteOff write
///        them, in a frame of the take's, its pass's RECORD step holding the undo.

#include "model/clip/instrument_clip.h"
#include "model/edits/record_note.h"
#include "model/model_stack.h"
#include "model/note/note_row.h"
#include "model/song/song.h"

import std.compat;

namespace deluge::ui::scenes::spec {

/// @brief A note recorded live at @p pos on @p clip's row for @p y (made where it lacks one).
/// @return The distance from the note to the next; 0 when the add was refused.
inline int32_t record_live_note(Song& song, InstrumentClip& clip, int32_t y, int32_t pos, uint8_t velocity = 90,
                                bool reversed = false) {
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* stack = setupModelStackWithTimelineCounter(memory, &song, &clip);
	ModelStackWithNoteRow* with_row = clip.getOrCreateNoteRowForYNote(y, stack);
	NoteRow* row = with_row->getNoteRow();
	return row != nullptr ? deluge::edits::record_note_on(song, clip, *row, pos, velocity, reversed) : 0;
}

/// @brief The live note-off on @p clip's row for @p y: @p end as the engine found it, its lift @p lift.
inline void end_live_note(Song& song, InstrumentClip& clip, int32_t y, const RecordedNoteEnd& end, uint8_t lift) {
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* stack = setupModelStackWithTimelineCounter(memory, &song, &clip);
	ModelStackWithNoteRow* with_row = clip.getNoteRowForYNote(y, stack);
	if (NoteRow* row = with_row->getNoteRow(); row != nullptr) {
		deluge::edits::record_note_end(song, clip, *row, end, lift);
	}
}

} // namespace deluge::ui::scenes::spec
