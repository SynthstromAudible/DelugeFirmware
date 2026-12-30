#include "model/edits/runtime_follow_ups.h"

#include "base/error.h"
#include "base/notify/outcome.h"
#include "definitions_cxx.hpp"
#include "model/clip/audio_clip.h"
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
#include "project/doc_audio_clip.h"
#include "util/outcome.h"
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
	Note* note = stack != nullptr ? row.write_notes().try_get(row.notes().first_at_or_after(pos)) : nullptr;
	if (note == nullptr || note->pos != pos) {
		return;
	}
	// If the play position is inside the note, it may start late
	int32_t how_far_into_note = static_cast<int32_t>(clip.player().live_pos(*stack, row)) - note->pos;
	if (how_far_into_note < 0) {
		how_far_into_note += stack->getLoopLength();
	}
	if (how_far_into_note < note->length) {
		clip.player().late_start(*stack, row, *note);
	}
}

namespace {

/// @brief Runs @p body with a model stack naming @p clip in @p song.
template <class Body>
void with_clip_stack(Song& song, ::Clip& clip, Body&& body) {
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	body(setupModelStackWithSong(memory, &song)->addTimelineCounter(&clip));
}

} // namespace

void clip_length_changed(Song& song, ::Clip& clip, uint32_t old_length, bool may_resync) {
	clip.play_record_length(); // the record's length overrides an extend the drain has not written
	clip.output->clipLengthChanged(song, &clip, static_cast<int32_t>(old_length));
	if (!playbackHandler.isEitherClockActive() || !song.isClipActive(&clip)) {
		return;
	}
	deluge::playback::MoveSection section{"Song::setClipLength"};
	with_clip_stack(song, clip, [&](auto* stack) {
		if (may_resync) {
			if (allowResyncingDuringClipLengthChange) {
				currentPlaybackMode->reSyncClip(stack, false, false); // no resume: that comes below
			}
		}
		else {
			playbackHandler.expectEvent();
		}
		clip.resumePlayback(stack);
	});
}

void sample_restored(Song& song, ::AudioClip& clip) {
	const deluge::project::DocAudioClip* record = clip.doc();
	if (record == nullptr) {
		return;
	}
	const bool same_file = clip.sampleHolder.filePath == record->file_path;
	const bool same_sample =
	    same_file && clip.sampleHolder.startPos == record->start_pos && clip.sampleHolder.endPos == record->end_pos;
	if (same_file && !same_sample) {
		// Only its markers moved (a shift, a trim): the file stays, its voice starts again from the markers put back
		const bool active =
		    playbackHandler.isEitherClockActive() && song.isClipActive(&clip) && clip.voiceSample != nullptr;
		clip.unassignVoiceSample(false);
		clip.deriveEngineFromDoc();
		if (clip.sampleHolder.audioFile != nullptr) {
			clip.sampleHolder.claimClusterReasons(clip.sampleControls.isCurrentlyReversed(), CLUSTER_ENQUEUE);
		}
		if (active) {
			deluge::playback::MoveSection section{"runtime::sample_restored"};
			with_clip_stack(song, clip, [&](auto* stack) {
				clip.expectEvent();
				clip.resumePlayback(stack, true);
			});
		}
		clip.notify_content_changed();
		return;
	}
	if (!same_sample) {
		clip.unassignVoiceSampleAndFile(true); // the old sample's voice and file go
	}
	clip.deriveEngineFromDoc();
	if (same_sample) {
		return;
	}
	if (clip.sampleHolder.filePath.empty()) {
		clip.dropSample();
	}
	else {
		if (const Error error = clip.sampleHolder.loadFile(false, false, true); error != Error::NONE) {
			deluge::outcome::failed(error, deluge::base::notify::Where::SessionEdit); // the clip stays, with no sample
		}
		if (playbackHandler.isEitherClockActive() && song.isClipActive(&clip)) {
			deluge::playback::MoveSection section{"runtime::sample_restored"};
			with_clip_stack(song, clip, [&](auto* stack) { clip.resumePlayback(stack); });
		}
	}
	clip.notify_content_changed(); // a view drawing its waveform starts again
}

} // namespace deluge::edits::runtime
