#include "model/edits/record_note.h"

#include "libdeluge/system.h"
#include "model/action/action_logger.h"
#include "model/clip/instrument_clip.h"
#include "model/edits/edit.h"
#include "model/edits/reversible_edit.h"
#include "model/edits/row_notes.h"
#include "model/edits/take_writes.h"
#include "model/model_stack.h"
#include "model/note/note.h"
#include "model/note/note_row.h"
#include "model/note/note_vector.h"
#include "model/project_bridge/row_stack.h"
#include "model/project_bridge/row_target.h"
#include "model/song/song.h"
#include "modulation/action/action_type.h"
#include "playback/recording_pass.h"
#include "util/structural_edit_probe.h"

import std.compat;

namespace deluge::edits {

int32_t write_recorded_note_on(NoteRow& row, ModelStackWithNoteRow* stack, int32_t pos, uint8_t velocity,
                               bool reversed) {
	auto* clip = static_cast<::InstrumentClip*>(stack->getTimelineCounter());
	if (reversed) {
		return row.attemptNoteAddReversed(stack, pos, velocity, clip->allowNoteTails(stack));
	}
	return row.attemptNoteAdd(pos, 1, velocity, row.getDefaultProbability(), row.getDefaultIterance(),
	                          row.getDefaultFill(stack), stack);
}

void write_recorded_note_end(NoteRow& row, const RecordedNoteEnd& end, uint8_t lift) {
	NoteVector& notes = row.write_notes();
	int32_t i = end.index;
	if (end.moves) {
		// A reversed take's wrap moves the note from the row's start to its end, under one section: the render never
		// sees the row a note short
		AudioExcludedSection section;
		deluge::noteStructuralEdit(deluge::StructuralContainer::ORDERED_POS_VECTOR); // the row a note short, guarded
		i = std::ssize(notes) - 1;
		notes.reposition_element(0, i); // in place: needs no room
	}
	Note& note = notes[i];
	note.pos = end.new_pos;
	note.length = end.length;
	note.lift = static_cast<uint8_t>(lift);
}

namespace {

/// @return The take's step for a write on @p row of @p clip: its pass's RECORD step, or none for a row undo cannot
///         name or with none to be had (an arrangement take, which records no undo).
Action* take_step(const ::InstrumentClip& clip, const NoteRow& row) {
	if (!bridge::address_of(clip, row)) {
		return nullptr;
	}
	return actionLogger.step_for(ActionType::RECORD, playback::current_pass());
}

} // namespace

int32_t record_note_on(::Song& song, ::InstrumentClip& clip, NoteRow& row, int32_t pos, uint8_t velocity,
                       bool reversed) {
	alignas(ModelStackWithNoteRow) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithNoteRow* stack = bridge::row_stack_of(memory, song, clip, row);
	if (stack == nullptr) {
		return 0;
	}
	int32_t distance = 0;
	record_take_writes(song, take_step(clip, row),
	                   [&] { distance = write_recorded_note_on(row, stack, pos, velocity, reversed); });
	return distance;
}

void record_note_end(::Song& song, ::InstrumentClip& clip, NoteRow& row, const RecordedNoteEnd& end, uint8_t lift) {
	record_take_writes(song, take_step(clip, row), [&] { write_recorded_note_end(row, end, lift); });
}

} // namespace deluge::edits
