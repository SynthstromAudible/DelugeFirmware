#include "model/instrument/live_note.h"

#include "base/notify/dirty_set.h"
#include "definitions_cxx.hpp"
#include "memory/heaps.h"
#include "model/clip/instrument_clip.h"
#include "model/drum/drum.h"
#include "model/instrument/kit.h"
#include "model/instrument/melodic_instrument.h"
#include "model/model_stack.h"
#include "model/note/note_row.h"
#include "model/project_bridge/row_stack.h"
#include "model/song/song.h"
#include "modulation/automation/record_events.h"
#include "modulation/params/param_manager.h"
#include "playback/mode/playback_mode.h"
#include "playback/mode/session.h"
#include "playback/playback_handler.h"
#include "processing/players/clip_player.h"
import std.compat;
import deluge.base.contract;

using namespace deluge::site::literals;

namespace deluge::model::live_note {

namespace {

/// @brief Whether a linear recording launches soon enough that a note now is its first: the session is about to
///        launch, @p clip is not already recording linearly, and some clip of @p output is about to start.
bool linear_recording_imminent(InstrumentClip& clip, Output& output) {
	if (currentPlaybackMode != &session || session.launchEventAtSwungTickCount == 0
	    || clip.getCurrentlyRecordingLinearly()) {
		return false;
	}
	const int32_t ticks_til_launch = session.launchEventAtSwungTickCount - playbackHandler.getActualSwungTickCount();
	const int32_t samples_til_launch = ticks_til_launch * playbackHandler.getTimePerInternalTick();
	return samples_til_launch <= kLinearRecordingEarlyFirstNoteAllowance
	       && currentSong->getClipWithOutputAboutToBeginLinearRecording(&output) != nullptr;
}

/// @brief The clip's notes changed: raise it for whoever draws them.
void notify_recorded(InstrumentClip& clip) {
	clip.notify_content_changed();
	deluge::base::notify::raise(deluge::base::notify::Dirty::NoteRows);
}

/// @brief Whether a recorded note's end goes into @p clip: recording the arrangement into its arrangement-only clip,
///        or the clip active in the song otherwise.
bool records_note_off(InstrumentClip& clip) {
	if (playbackHandler.recording == RecordingMode::ARRANGEMENT) {
		return clip.isArrangementOnlyClip();
	}
	return currentSong->isClipActive(&clip);
}

/// @brief A note's end lets go of the expression params its row's note held.
void release_expression(NoteRow* row) {
	if (row == nullptr) {
		return;
	}
	if (ExpressionParamSet* params = row->paramManager.getExpressionParamSet(); params != nullptr) {
		params->cancelAllOverriding();
	}
}

/// @brief Before a recorded note finds its row: what the render changed in the take is recorded (and a row it waited
///        for made) first, where no gesture holds a step.
void commit_take_before(bool record) {
	if (record && !deluge::memory::onRenderTier() && currentSong != nullptr) {
		deluge::modulation::commit_take(*currentSong);
	}
}

} // namespace

bool melodic_on(ModelStackWithTimelineCounter& stack, MelodicInstrument& instrument, int32_t note, const NoteOn& on,
                bool record) {
	commit_take_before(record);
	auto* clip = static_cast<InstrumentClip*>(stack.getTimelineCounterAllowNull());
	ModelStackWithNoteRow* with_row =
	    clip != nullptr ? clip->getNoteRowForYNote(note, &stack) : stack.addNoteRow(0, nullptr);
	if (const NoteRow* row = with_row->getNoteRowAllowNull();
	    row != nullptr && clip != nullptr && deluge::players::row_sounding(*clip, *row)) {
		return false;
	}

	if (clip != nullptr && record && clip->armedForRecording) {
		bool early = false;
		bool record_now = false;
		if (playbackHandler.recording == RecordingMode::ARRANGEMENT && clip->isArrangementOnlyClip()) {
			record_now = true;
		}
		else if (on.in_count_in) {
			// The count-in only lets a note through when it is very nearly over: the note is the recording's first.
			early = true;
		}
		else if (linear_recording_imminent(*clip, instrument)) {
			early = true;
		}
		else if (currentSong->isClipActive(clip)) {
			record_now = true;
		}

		if (early) {
			instrument.earlyNotes[note] = {
			    .velocity = static_cast<uint8_t>(on.velocity),
			    .still_active = clip->allowNoteTails(with_row),
			};
		}
		else if (record_now) {
			clip->possiblyCloneForArrangementRecording(&stack);
			clip = static_cast<InstrumentClip*>(stack.getTimelineCounter()); // The clone, if it cloned.
			with_row = clip->getOrCreateNoteRowForYNote(note, &stack);
			if (with_row->getNoteRowAllowNull() != nullptr) {
				clip->recordNoteOn(with_row, on.velocity, false, on.record_mpe ? on.mpe.data() : nullptr,
				                   on.midi_channel);
				notify_recorded(*clip);
			}
		}
	}

	instrument.beginAuditioningForNote(stack.toWithSong(), note, on.velocity, on.mpe.data(), on.midi_channel);
	return true;
}

void melodic_off(ModelStackWithTimelineCounter& stack, MelodicInstrument& instrument, int32_t note, int32_t velocity,
                 bool record) {
	commit_take_before(record);
	auto* clip = static_cast<InstrumentClip*>(stack.getTimelineCounterAllowNull());
	ModelStackWithNoteRow* with_row =
	    clip != nullptr ? clip->getNoteRowForYNote(note, &stack) : stack.addNoteRow(0, nullptr);
	NoteRow* row = with_row->getNoteRowAllowNull();
	// Only a note the instrument is auditioning was recorded starting, so only its end is recorded.
	if (row != nullptr && record && instrument.notesAuditioned.contains(note) && records_note_off(*clip)) {
		clip->recordNoteOff(with_row, velocity);
		notify_recorded(*clip);
	}
	release_expression(row);
	// The sound ends even if the instrument has no record of the note, so a note-off never leaves one stuck (MIDI thru
	// to an external synth while learn is held can start one the instrument did not log).
	instrument.endAuditioningForNote(stack.toWithSong(), note, velocity);
}

bool drum_on(ModelStackWithTimelineCounter& stack, Kit& kit, Drum& drum, const NoteOn& on, bool record) {
	commit_take_before(record);
	auto* clip = static_cast<InstrumentClip*>(stack.getTimelineCounterAllowNull());

	bool early = false;
	// Even when this is false here, recording the arrangement into its own clip makes it true below.
	bool record_now = record && clip != nullptr && currentSong->isClipActive(clip) && clip->armedForRecording;
	if (record && clip != nullptr) {
		if (playbackHandler.recording == RecordingMode::ARRANGEMENT) {
			clip->possiblyCloneForArrangementRecording(&stack);
			clip = static_cast<InstrumentClip*>(stack.getTimelineCounter()); // The clone, if it cloned.
			if (clip->isArrangementOnlyClip()) {
				record_now = true;
			}
		}
		else if (on.in_count_in || linear_recording_imminent(*clip, kit)) {
			early = true;
			record_now = false;
		}
	}

	if (!drum.lane()) {
		return false;
	}
	ModelStackWithNoteRow* with_row = deluge::bridge::drum_stack_on(stack, kit, clip, *drum.lane());
	NoteRow* row = with_row != nullptr ? with_row->getNoteRowAllowNull() : nullptr;
	if (with_row == nullptr || (clip != nullptr && row == nullptr)) {
		return false; // A drum with no row in the clip is not sounded.
	}

	if (early) {
		drum.recordNoteOnEarly(on.velocity, clip != nullptr && clip->allowNoteTails(with_row));
	}
	if (row != nullptr && clip != nullptr && deluge::players::row_sounding(*clip, *row)) {
		return false;
	}
	if (row != nullptr && record_now) {
		clip->recordNoteOn(with_row, on.velocity, false, on.record_mpe ? on.mpe.data() : nullptr);
		notify_recorded(*clip);
	}
	deluge::contract::check(
	    !(row != nullptr && drum.type == DrumType::SOUND && !row->paramManager.containsAnyMainParamCollections()),
	    "E326"_f);
	kit.audition_on(*stack.song, clip, *drum.lane(), on.velocity, on.mpe.data(), on.midi_channel);
	return true;
}

void drum_off(ModelStackWithTimelineCounter& stack, Kit& kit, Drum& drum, int32_t velocity, bool record) {
	commit_take_before(record);
	auto* clip = static_cast<InstrumentClip*>(stack.getTimelineCounterAllowNull());
	if (!drum.lane()) {
		return;
	}
	ModelStackWithNoteRow* with_row = deluge::bridge::drum_stack_on(stack, kit, clip, *drum.lane());
	NoteRow* row = with_row != nullptr ? with_row->getNoteRowAllowNull() : nullptr;
	if (with_row == nullptr || (clip != nullptr && row == nullptr)) {
		return;
	}
	if (row != nullptr && record && drum.auditioned && records_note_off(*clip)) {
		clip->recordNoteOff(with_row, velocity);
		notify_recorded(*clip);
	}
	release_expression(row);
	// Even if the drum is not marked auditioned, so two note-ons never leave one stuck.
	kit.audition_off(*stack.song, clip, *drum.lane());
}

} // namespace deluge::model::live_note
