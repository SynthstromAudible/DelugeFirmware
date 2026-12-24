#include "playback/take_handler.h"

#include "base/notify/outcome.h"
#include "definitions_cxx.hpp"
#include "model/clip/clip.h"
#include "model/edits/take_facts.h"
#include "model/model_stack.h"
#include "model/output.h"
#include "model/song/song.h"
#include "playback/mode/arrangement.h"
#include "playback/mode/playback_mode.h"
#include "playback/mode/session.h"
#include "playback/playback_handler.h"
#include "util/outcome.h"

import std.compat;

namespace deluge::playback {

namespace {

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
	/// The take aborts, and its clip goes off, unless that would surprise: playback stopped or not the session's, the
	/// clip soloing, its overdubs recording in place (it keeps playing what it had), or the clip on screen.
	static void undo_fact(::Song& song, edits::TakeBegan& fact) {
		::Clip* const clip = song.clipForId(std::to_underlying(fact.clip));
		if (clip == nullptr) {
			return; // the song no longer holds it
		}
		clip->abortRecording();
		if (!song.isClipActive(clip) || !playbackHandler.isEitherClockActive() || currentPlaybackMode != &session
		    || clip->soloingInSessionMode || !clip->shouldCloneForOverdubs()) {
			return;
		}
		// Whether the clip on screen is viewed is the UI's: it keeps it on when it shows it. With no host nothing
		// views it
		if (song.getCurrentClip() == clip && base::notify::outcome_host_installed()) {
			outcome::raise(base::notify::OutcomeKind::TakeUndone, base::notify::ClipOutcome{clip->id()});
			return;
		}
		toggle(song, *clip);
	}
	/// The clip goes on again, unless another clip soloing is why it shows off.
	static void redo_fact(::Song& song, edits::TakeBegan& fact) {
		::Clip* const clip = song.clipForId(std::to_underlying(fact.clip));
		if (clip == nullptr || song.isClipActive(clip) || song.getAnyClipsSoloing()) {
			return;
		}
		toggle(song, *clip);
	}

	/// The overdub stops: no longer the current clip, its notes stopped, its recording aborted, disarmed and unsoloed.
	/// Whether it was on is noted for the redo.
	static void undo_fact(::Song& song, edits::OverdubBegan& fact) {
		::Clip* const clip = song.clipForId(std::to_underlying(fact.clip));
		if (clip == nullptr) {
			return;
		}
		if (song.getCurrentClip() == clip) {
			song.setCurrentClip(nullptr);
		}
		clip->stopAllNotesPlaying(&song); // MIDI-controlled auditioning, stuck notes
		fact.was_on = session.deletingClipWhichCouldBeAbandonedOverdub(clip);
		clip->abortRecording();
		clip->setArmState(ArmState::OFF);
		if (clip->soloingInSessionMode) {
			session.unsoloClip(clip);
		}
	}
	/// It comes back disarmed, on if it was on (not while the arrangement plays), and its output's active clip if the
	/// output has none.
	static void redo_fact(::Song& song, edits::OverdubBegan& fact) {
		::Clip* const clip = song.clipForId(std::to_underlying(fact.clip));
		if (clip == nullptr) {
			return;
		}
		clip->activeIfNoSolo = false; // so it can be toggled on below
		clip->setArmState(ArmState::OFF);
		int32_t index = song.live.clips.session_clips.getIndexForClip(clip);
		if (fact.was_on && index >= 0 && !(playbackHandler.playbackState && currentPlaybackMode == &arrangement)) {
			session.toggleClipStatus(clip, &index, true, 0);
		}
		if (clip->output != nullptr && clip->output->getActiveClip() == nullptr) {
			alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
			(void)clip->output->setActiveClip(setupModelStackWithTimelineCounter(memory, &song, clip));
		}
	}

	/// @p clip's session status toggled at once.
	static void toggle(::Song& song, ::Clip& clip) {
		int32_t index = song.live.clips.session_clips.getIndexForClip(&clip);
		session.toggleClipStatus(&clip, &index, true, 0);
	}

	/// A tempoless take's playback stops, unless an external clock drives it.
	static void undo_fact(::Song& /*song*/, edits::PlaybackBegan& /*fact*/) {
		if (playbackHandler.isInternalClockActive()) {
			playbackHandler.endPlayback();
		}
	}
	/// It starts again on the internal clock, unless something plays.
	static void redo_fact(::Song& /*song*/, edits::PlaybackBegan& /*fact*/) {
		if (!playbackHandler.playbackState) {
			playbackHandler.setupPlaybackUsingInternalClock();
		}
	}
};

} // namespace

void install_take_handler() noexcept {
	static SessionTakeHandler handler;
	edits::set_take_handler(&handler);
}

} // namespace deluge::playback
