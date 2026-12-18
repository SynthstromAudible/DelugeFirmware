#include "model/edits/runtime_follow_ups.h"

#include "model/clip/clip.h"
#include "model/clip/instrument_clip.h"
#include "model/model_stack.h"
#include "model/note/note.h"
#include "model/note/note_row.h"
#include "model/output.h"
#include "model/project_bridge/row_stack.h"
#include "model/settings/runtime_feature_settings.h"
#include "model/song/song.h"
#include "playback/mode/playback_mode.h"
#include "playback/move_section.h"
#include "playback/playback_handler.h"
import std.compat;

extern bool allowResyncingDuringClipLengthChange; // song.cpp: lowered across the undo of a run a lengthening replaces

namespace deluge::edits::runtime {

void note_placed(Song& song, ::InstrumentClip& clip, ::NoteRow& row, int32_t pos) {
	if (!playbackHandler.isEitherClockActive() || !song.isClipActive(&clip) || row.muted()) {
		return;
	}
	clip.expectEvent();
	if (runtimeFeatureSettings.get(RuntimeFeatureSettingType::CatchNotes) != RuntimeFeatureStateToggle::On) {
		return;
	}
	alignas(ModelStackWithNoteRow) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithNoteRow* stack = bridge::row_stack_of(memory, song, clip, row);
	Note* note = stack != nullptr ? row.notes.tryGet(row.notes.firstAtOrAfter(pos)) : nullptr;
	if (note == nullptr || note->pos != pos) {
		return;
	}
	// If the play position is inside the note, it may start late
	int32_t how_far_into_note = static_cast<int32_t>(row.getLivePos(stack)) - note->pos;
	if (how_far_into_note < 0) {
		how_far_into_note += stack->getLoopLength();
	}
	if (how_far_into_note < note->getLength()) {
		row.attemptLateStartOfNextNoteToPlay(stack, note);
	}
}

void clip_length_changed(Song& song, ::Clip& clip, uint32_t old_length, bool may_resync) {
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* stack = setupModelStackWithSong(memory, &song)->addTimelineCounter(&clip);
	clip.output->clipLengthChanged(song, &clip, static_cast<int32_t>(old_length));
	if (playbackHandler.isEitherClockActive() && song.isClipActive(&clip)) {
		deluge::playback::MoveSection section{"Song::setClipLength"};
		if (may_resync) {
			if (allowResyncingDuringClipLengthChange) {
				currentPlaybackMode->reSyncClip(stack, false, false); // no resume: that comes below
			}
		}
		else {
			playbackHandler.expectEvent();
		}
		clip.resumePlayback(stack);
	}
}

} // namespace deluge::edits::runtime
