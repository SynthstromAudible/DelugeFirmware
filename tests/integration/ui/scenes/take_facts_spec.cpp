// A take's facts on its step: what began with it (a take, an overdub, playback), handed on undo and redo to the take
// handler the app installs, which does what the session and playback make of each.

#include "app/hosts.h"
#include "definitions_cxx.hpp"
#include "model/action/action.h"
#include "model/action/action_logger.h"
#include "model/clip/audio_clip.h"
#include "model/clip/clip.h"
#include "model/edits/take_facts.h"
#include "model/output.h"
#include "model/song/song.h"
#include "modulation/action/action_type.h"
#include "playback/mode/arrangement.h"
#include "playback/mode/playback_mode.h"
#include "playback/mode/session.h"
#include "playback/playback_handler.h"
#include "playback/take_handler.h"
#include "ports/engine_host.h"
#include "ports/session_root.h"

#include "processing/audio_output.h"
#include "project/lane_write_scope.h"
#include "project/topology/ids.h"
#include "support/song_fixture.h"

#include <cstdint>

#include "ui/scenes/root_kinds.h"

#include "cppspec.hpp"
#include "support/matchers/contract_matchers.h"
#include "support/spec_main.h"

using namespace deluge::ui::scenes;
using deluge::edits::OverdubBegan;
using deluge::edits::PlaybackBegan;
using deluge::edits::TakeBegan;
using deluge::project::ClipId;
using deluge::test::matchers::calling;

namespace {

/// A clean history with the session view the root UI.
void fresh() {
	deluge::app::change_root(deluge::ui::scenes::root_kind::kSession);
	actionLogger.deleteAllLogs();
}

/// A RECORD step holding @p fact alone.
Action* step_with(deluge::edits::TakeFact fact) {
	Action* step = actionLogger.getNewAction(ActionType::RECORD, ActionAddition::NOT_ALLOWED);
	if (step != nullptr) {
		(void)step->add_fact(fact);
		actionLogger.closeAction(ActionType::RECORD);
	}
	return step;
}

/// The session playing on the internal clock.
void play_session() {
	currentPlaybackMode = &::session;
	playbackHandler.setupPlaybackUsingInternalClock();
}

/// Playback stopped, and the session the playback mode again.
void stop() {
	if (playbackHandler.playbackState != 0) {
		playbackHandler.endPlayback();
	}
	currentPlaybackMode = &::session;
}

/// @p clip's id.
ClipId id_of(const Clip& clip) {
	return ClipId{clip.id()};
}

/// @return Whether @p clip plays, or is armed to start at the session's next launch.
bool on_or_starting(Song& song, Clip& clip) {
	return song.isClipActive(&clip) || clip.armState == ArmState::ON_NORMAL;
}

/// A take on @p clip, on in the session and not the clip on screen, undone while the session plays.
/// @return Whether the clip is on after the undo; on, when there was no step or the undo was refused.
bool on_after_take_undo(Song& song, Clip& clip) {
	fresh();
	song.setCurrentClip(nullptr);
	clip.activeIfNoSolo = true;
	if (step_with(TakeBegan{id_of(clip)}) == nullptr) {
		return true; // no step to undo: the clip stays as it was
	}
	play_session();
	const bool on = actionLogger.revert(BEFORE, false, false) ? song.isClipActive(&clip) : true;
	stop();
	return on;
}

} // namespace

// clang-format off
describe take_facts("take facts", ${
	it("stops playback a tempoless take started when its step is undone, and starts it again on redo", _ {
		spec::SongFixture f = spec::make_synth_song();
		fresh();
		playbackHandler.setupPlaybackUsingInternalClock();
		expect(playbackHandler.isInternalClockActive()).to_be_true();
		expect(step_with(PlaybackBegan{})).not_().to_be_null();
		expect(actionLogger.revert(BEFORE, false, false)).to_be_true();
		expect(static_cast<int32_t>(playbackHandler.playbackState)).to_equal(0);
		expect(actionLogger.revert(AFTER, false, false)).to_be_true();
		expect(playbackHandler.isInternalClockActive()).to_be_true();
		playbackHandler.endPlayback();
		fresh();
	});

	it("leaves playback running on undo when an external clock drives it", _ {
		spec::SongFixture f = spec::make_synth_song();
		fresh();
		expect(step_with(PlaybackBegan{})).not_().to_be_null();
		const uint8_t state = playbackHandler.playbackState;
		playbackHandler.playbackState = PLAYBACK_SWITCHED_ON | PLAYBACK_CLOCK_EXTERNAL_ACTIVE;
		expect(actionLogger.revert(BEFORE, false, false)).to_be_true();
		expect(static_cast<int32_t>(playbackHandler.playbackState))
		    .to_equal(PLAYBACK_SWITCHED_ON | PLAYBACK_CLOCK_EXTERNAL_ACTIVE);
		playbackHandler.playbackState = state;
		fresh();
	});

	it("undoes a step holding only facts", _ {
		spec::SongFixture f = spec::make_synth_song();
		fresh();
		Action* step = step_with(PlaybackBegan{});
		expect(step).not_().to_be_null();
		expect(step->holds_facts()).to_be_true();
		actionLogger.drop_newest_step_if_empty();
		expect(actionLogger.firstAction[BEFORE]).to_equal(step);
		expect(actionLogger.revert(BEFORE, false, false)).to_be_true();
		if (playbackHandler.playbackState != 0) {
			playbackHandler.endPlayback();
		}
		fresh();
	});

	it("fails a contract when a step's facts revert with no handler installed", _ {
		spec::SongFixture f = spec::make_synth_song();
		fresh();
		expect(step_with(PlaybackBegan{})).not_().to_be_null();
		deluge::edits::set_take_handler(nullptr);
		to_violate_contract(expect(calling([] { (void)actionLogger.revert(BEFORE, false, false); })), "E491");
		deluge::playback::install_take_handler();
		fresh();
	});
	it("turns a take's clip off when the take's step is undone, and on again on redo", _ {
		spec::SongFixture f = spec::make_synth_song();
		expect(on_after_take_undo(*f.song, *f.clip)).to_be_false();
		play_session();
		expect(actionLogger.revert(AFTER, false, false)).to_be_true();
		expect(f.song->isClipActive(f.clip)).to_be_true();
		stop();
		fresh();
	});

	it("keeps a soloed clip on when its take is undone", _ {
		spec::SongFixture f = spec::make_synth_song();
		f.clip->soloingInSessionMode = true;
		f.song->reassessWhetherAnyClipsSoloing();
		expect(on_after_take_undo(*f.song, *f.clip)).to_be_true();
		f.clip->soloingInSessionMode = false;
		f.song->reassessWhetherAnyClipsSoloing();
		fresh();
	});

	it("keeps a clip whose overdubs record in place on when its take is undone", _ {
		spec::AudioSongFixture f = spec::make_audio_clip_song();
		{
			const deluge::project::DefaultWriteScope scope{deluge::project::LaneWrite::Load};
			f.output->setMode(AudioOutputMode::looper);
		}
		expect(f.clip->shouldCloneForOverdubs()).to_be_false();
		expect(on_after_take_undo(*f.song, *f.clip)).to_be_true();
		fresh();
	});

	it("hands the clip on screen to the UI when its take is undone, and the song view turns it off", _ {
		spec::SongFixture f = spec::make_synth_song();
		deluge::ports::installEngineHost();
		fresh();
		f.song->setCurrentClip(f.clip);
		f.clip->activeIfNoSolo = true;
		expect(step_with(TakeBegan{id_of(*f.clip)})).not_().to_be_null();
		play_session();
		expect(actionLogger.revert(BEFORE, false, false)).to_be_true();
		expect(f.song->isClipActive(f.clip)).to_be_false(); // a clip view would keep it: root_view_spec
		stop();
		fresh();
	});

	it("keeps the clip on when its take is undone with playback stopped", _ {
		spec::SongFixture f = spec::make_synth_song();
		fresh();
		f.song->setCurrentClip(nullptr);
		f.clip->activeIfNoSolo = true;
		expect(step_with(TakeBegan{id_of(*f.clip)})).not_().to_be_null();
		expect(actionLogger.revert(BEFORE, false, false)).to_be_true();
		expect(f.song->isClipActive(f.clip)).to_be_true();
		fresh();
	});

	it("skips a take fact whose clip has gone", _ {
		spec::SongFixture f = spec::make_synth_song();
		fresh();
		f.song->setCurrentClip(nullptr);
		f.clip->activeIfNoSolo = true;
		expect(step_with(TakeBegan{ClipId{f.clip->id() + 100}})).not_().to_be_null();
		expect(step_with(OverdubBegan{ClipId{f.clip->id() + 100}})).not_().to_be_null();
		play_session();
		expect(actionLogger.revert(BEFORE, false, false)).to_be_true();
		expect(actionLogger.revert(BEFORE, false, false)).to_be_true();
		expect(f.song->isClipActive(f.clip)).to_be_true();
		stop();
		fresh();
	});

	it("stops and disarms an overdub when its step is undone, and starts it again on redo when it was on", _ {
		spec::SongFixture f = spec::make_synth_song();
		fresh();
		f.clip->activeIfNoSolo = true;
		f.clip->setArmState(ArmState::ON_NORMAL);
		expect(step_with(OverdubBegan{id_of(*f.clip)})).not_().to_be_null();
		play_session();
		expect(actionLogger.revert(BEFORE, false, false)).to_be_true();
		expect(f.clip->armState).to_equal(ArmState::OFF);
		expect(f.song->getCurrentClip()).not_().to_equal(static_cast<Clip*>(f.clip));
		expect(actionLogger.revert(AFTER, false, false)).to_be_true();
		expect(on_or_starting(*f.song, *f.clip)).to_be_true(); // the session launches it at its next launch
		stop();
		fresh();
	});

	it("leaves a redone overdub off while the arrangement plays", _ {
		spec::SongFixture f = spec::make_synth_song();
		fresh();
		f.clip->activeIfNoSolo = true;
		expect(step_with(OverdubBegan{id_of(*f.clip)})).not_().to_be_null();
		expect(actionLogger.revert(BEFORE, false, false)).to_be_true();
		const uint8_t state = playbackHandler.playbackState;
		playbackHandler.playbackState = PLAYBACK_SWITCHED_ON | PLAYBACK_CLOCK_INTERNAL_ACTIVE;
		currentPlaybackMode = &arrangement;
		expect(actionLogger.revert(AFTER, false, false)).to_be_true();
		expect(on_or_starting(*f.song, *f.clip)).to_be_false(); // neither on nor armed to start
		playbackHandler.playbackState = state;
		currentPlaybackMode = &::session;
		fresh();
	});

	it("makes a redone overdub its output's active clip when the output has none", _ {
		spec::SongFixture f = spec::make_synth_song();
		fresh();
		expect(step_with(OverdubBegan{id_of(*f.clip)})).not_().to_be_null();
		expect(actionLogger.revert(BEFORE, false, false)).to_be_true();
		(void)f.clip->output->setActiveClip(nullptr);
		expect(f.clip->output->getActiveClip()).to_be_null();
		expect(actionLogger.revert(AFTER, false, false)).to_be_true();
		expect(f.clip->output->getActiveClip()).to_equal(static_cast<Clip*>(f.clip));
		fresh();
	});
});
// clang-format on

DELUGE_SPEC(take_facts_spec, take_facts)
