#include "playback/take_handler.h"

#include "base/notify/outcome.h"
#include "definitions_cxx.hpp"
#include "model/clip/clip.h"
#include "model/clip/clip_writes.h"
#include "model/clip/unlisted_clips.h"
#include "model/edits/take_facts.h"
#include "model/edits/take_follower.h"
#include "model/model_stack.h"
#include "model/output.h"
#include "model/song/song.h"
#include "playback/mode/arrangement.h"
#include "playback/mode/playback_mode.h"
#include "playback/mode/session.h"
#include "playback/playback_handler.h"
#include "project/topology/ids.h"
#include "util/outcome.h"

import std.compat;

namespace deluge::playback {

namespace {

/// @p clip's session status toggled at once.
void toggle(::Song& song, ::Clip& clip) {
	int32_t index = song.live.clips.session_clips.getIndexForClip(&clip);
	session.toggleClipStatus(&clip, &index, true, 0);
}

/// @return Whether the arrangement plays: an overdub's launch stays where it is then.
bool arrangement_plays() {
	return playbackHandler.playbackState != 0 && currentPlaybackMode == &arrangement;
}

/// The take aborts, and its clip goes off, unless that would surprise: playback stopped or not the session's, the clip
/// soloing, its overdubs recording in place (it keeps playing what it had), or the clip on screen.
void undo_take(::Song& song, project::ClipId id) {
	::Clip* const clip = song.clipForId(std::to_underlying(id));
	if (clip == nullptr) {
		return; // the song no longer holds it
	}
	clip->abortRecording();
	if (!song.isClipActive(clip) || !playbackHandler.isEitherClockActive() || currentPlaybackMode != &session
	    || clip->soloingInSessionMode || !clip->shouldCloneForOverdubs()) {
		return;
	}
	// Whether the clip on screen is viewed is the UI's: it keeps it on when it shows it. With no host nothing views it
	if (song.getCurrentClip() == clip && base::notify::outcome_host_installed()) {
		outcome::raise(base::notify::OutcomeKind::TakeUndone, base::notify::ClipOutcome{clip->id()});
		return;
	}
	toggle(song, *clip);
}

/// The clip goes on again, unless another clip soloing is why it shows off.
void redo_take(::Song& song, project::ClipId id) {
	::Clip* const clip = song.clipForId(std::to_underlying(id));
	if (clip == nullptr || song.isClipActive(clip) || song.getAnyClipsSoloing()) {
		return;
	}
	toggle(song, *clip);
}

/// The listed overdub stops: no longer the current clip, its notes stopped, its recording aborted, disarmed and
/// unsoloed; its output's other session clip goes on if it was on.
/// @return Whether it was on.
bool stop_overdub(::Song& song, ::Clip& clip) {
	if (song.getCurrentClip() == &clip) {
		song.setCurrentClip(nullptr);
	}
	clip.stopAllNotesPlaying(&song); // MIDI-controlled auditioning, stuck notes
	const bool was_on = session.deletingClipWhichCouldBeAbandonedOverdub(&clip);
	clip.abortRecording();
	clip.setArmState(ArmState::OFF);
	if (clip.soloingInSessionMode) {
		session.unsoloClip(&clip);
	}
	return was_on;
}

/// The overdub @p clip the step's records took out of the lists, stopping it: its output's other session clip goes on
/// if it was on as it went (not while the arrangement plays).
/// @return Whether it was on.
bool hand_on_removed(::Song& song, ::Clip& clip, const model::ClipLaunch& removed) {
	if (removed.active_if_no_solo && !arrangement_plays()) {
		int32_t index = 0;
		if (::Clip* other = song.getSessionClipWithOutput(clip.output, -1, &clip, &index, true); other != nullptr) {
			session.toggleClipStatus(other, &index, true, 0);
		}
	}
	return removed.active_if_no_solo;
}

/// It comes back disarmed, on if it was on (not while the arrangement plays), and its output's active clip if the
/// output has none.
void restart_overdub(::Song& song, ::Clip& clip, bool was_on) {
	clip.activeIfNoSolo = false; // so it can be toggled on below
	clip.setArmState(ArmState::OFF);
	int32_t index = song.live.clips.session_clips.getIndexForClip(&clip);
	if (was_on && index >= 0 && !arrangement_plays()) {
		session.toggleClipStatus(&clip, &index, true, 0);
	}
	if (clip.output != nullptr && clip.output->getActiveClip() == nullptr) {
		alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
		(void)clip.output->setActiveClip(setupModelStackWithTimelineCounter(memory, &song, &clip));
	}
}

/// A tempoless take's playback stops, unless an external clock drives it.
void end_take_playback() {
	if (playbackHandler.isInternalClockActive()) {
		playbackHandler.endPlayback();
	}
}

/// It starts again on the internal clock, unless something plays.
void start_take_playback() {
	if (!playbackHandler.playbackState) {
		playbackHandler.setupPlaybackUsingInternalClock();
	}
}

/// @brief What the session and playback make of a take's facts.
class SessionTakeHandler final : public edits::TakeHandler {
public:
	void undo(::Song& song, edits::TakeFact& fact) override {
		std::visit([&](auto& f) { undo_fact(song, f); }, fact);
	}
	void redo(::Song& song, edits::TakeFact& fact) override {
		std::visit([&](auto& f) { redo_fact(song, f); }, fact);
	}

private:
	static void undo_fact(::Song& song, edits::TakeBegan& fact) { undo_take(song, fact.clip); }
	static void redo_fact(::Song& song, edits::TakeBegan& fact) { redo_take(song, fact.clip); }
	static void undo_fact(::Song& song, edits::OverdubBegan& fact) {
		if (::Clip* const clip = song.clipForId(std::to_underlying(fact.clip)); clip != nullptr) {
			fact.was_on = stop_overdub(song, *clip);
		}
	}
	static void redo_fact(::Song& song, edits::OverdubBegan& fact) {
		if (::Clip* const clip = song.clipForId(std::to_underlying(fact.clip)); clip != nullptr) {
			restart_overdub(song, *clip, fact.was_on);
		}
	}
	static void undo_fact(::Song& /*song*/, edits::PlaybackBegan& /*fact*/) { end_take_playback(); }
	static void redo_fact(::Song& /*song*/, edits::PlaybackBegan& /*fact*/) { start_take_playback(); }
};

/// @brief What the session and playback make of a take record put back.
class SessionTakeActions final : public edits::TakeActions {
public:
	void undo_take(::Song& song, project::ClipId clip) override { playback::undo_take(song, clip); }
	void redo_take(::Song& song, project::ClipId clip) override { playback::redo_take(song, clip); }
	bool undo_overdub(::Song& song, project::ClipId id, const model::ClipLaunch* removed) override {
		if (removed == nullptr) {
			::Clip* const clip = song.clipForId(std::to_underlying(id));
			return clip != nullptr && stop_overdub(song, *clip);
		}
		const model::UnlistedClip* const kept = song.live.unlisted_clips.find(id);
		return kept != nullptr && kept->clip != nullptr && hand_on_removed(song, *kept->clip, *removed);
	}
	void redo_overdub(::Song& song, project::ClipId id, bool was_on) override {
		if (::Clip* const clip = song.clipForId(std::to_underlying(id)); clip != nullptr) {
			restart_overdub(song, *clip, was_on);
		}
	}
	void undo_playback() override { end_take_playback(); }
	void redo_playback() override { start_take_playback(); }
};

} // namespace

void install_take_handler() noexcept {
	static SessionTakeHandler handler;
	static SessionTakeActions actions;
	edits::set_take_handler(&handler);
	edits::set_take_actions(&actions);
}

} // namespace deluge::playback
