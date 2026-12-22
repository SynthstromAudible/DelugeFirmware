#include "playback/take_handler.h"

#include "model/edits/take_facts.h"
#include "model/song/song.h"
#include "playback/playback_handler.h"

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
	static void undo_fact(::Song& /*song*/, edits::TakeBegan& /*fact*/) { std::unreachable(); }
	static void redo_fact(::Song& /*song*/, edits::TakeBegan& /*fact*/) { std::unreachable(); }
	static void undo_fact(::Song& /*song*/, edits::OverdubBegan& /*fact*/) { std::unreachable(); }
	static void redo_fact(::Song& /*song*/, edits::OverdubBegan& /*fact*/) { std::unreachable(); }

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
