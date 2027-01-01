// A take's records: what each recording pass began (a take, an overdub, playback), as the take store's records. The
// take follower follows each pair an undo or a redo puts back, once the step's other records are back.

#include "app/hosts.h"
#include "base/error.h"
#include "definitions_cxx.hpp"
#include "model/action/action.h"
#include "model/action/action_logger.h"
#include "model/action/step_label.h"
#include "model/clip/audio_clip.h"
#include "model/clip/clip.h"
#include "model/clip/clip_writes.h"
#include "model/edits/clip_edits.h"
#include "model/edits/commit.h"
#include "model/edits/edit.h"
#include "model/edits/recording.h"
#include "model/edits/set_song_settings.h"
#include "model/edits/take_edits.h"
#include "model/output.h"
#include "model/song/song.h"
#include "modulation/action/action_type.h"
#include "playback/mode/arrangement.h"
#include "playback/mode/playback_mode.h"
#include "playback/mode/session.h"
#include "playback/playback_handler.h"
#include "playback/recording_pass.h"
#include "ports/engine_host.h"
#include "ports/session_root.h"

#include "processing/audio_output.h"
#include "project/lane_write_scope.h"
#include "project/topology/ids.h"
#include "support/song_fixture.h"

#include <cstdint>

#include "ui/scenes/root_kinds.h"

#include "cppspec.hpp"
#include "support/spec_main.h"

using namespace deluge::ui::scenes;
using deluge::Error;
using deluge::project::ClipId;
using deluge::project::TakeKey;
using deluge::project::TakeKind;
using deluge::project::TakeMark;

namespace {

/// A clean history with the session view the root UI, the pass a fresh one.
void fresh() {
	deluge::app::change_root(deluge::ui::scenes::root_kind::kSession);
	actionLogger.deleteAllLogs();
	deluge::playback::begin_pass();
}

/// A RECORD step of its own holding @p kind's mark of @p clip alone, as the current pass's.
Action* step_with(Song& song, TakeKind kind, ClipId clip = ClipId{}) {
	deluge::edits::Context ctx{song, song.project};
	deluge::edits::MarkTake mark{TakeKey{.kind = kind, .clip = clip},
	                             TakeMark{.serial = std::to_underlying(deluge::playback::current_pass())}};
	if (deluge::edits::apply(ctx, mark, deluge::model::StepLabel{.type = ActionType::RECORD}) != Error::NONE) {
		return nullptr;
	}
	actionLogger.closeAction(ActionType::RECORD);
	deluge::playback::begin_pass(); // the next mark is a later pass's
	return actionLogger.firstAction[BEFORE];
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
	if (step_with(song, TakeKind::Take, id_of(clip)) == nullptr) {
		return true; // no step to undo: the clip stays as it was
	}
	play_session();
	const bool on = actionLogger.revert(BEFORE, false, false) ? song.isClipActive(&clip) : true;
	stop();
	return on;
}

/// An overdub on @p f's output, a clone of its clip, on in the session: handed in unrecorded, then marked and its
/// listing claimed in one pass's step, as a take's hand-in and start recording do.
/// @return The overdub.
Clip* overdub_of(spec::SongFixture& f) {
	deluge::edits::Context ctx{*f.song, f.song->project};
	const deluge::playback::RecordingPass pass = deluge::playback::current_pass();
	deluge::edits::AddClip add{deluge::project::TrackId{f.instrument->id().value_or(0)},
	                           deluge::model::ClipList::Session, 1, id_of(*f.clip)};
	const bool added = [&] {
		const deluge::project::LaneWriteScope scope{deluge::project::LaneWrite::Edit}; // as the drain's hand-in
		const deluge::edits::RecordNothing recording{f.song->project};
		return add.apply(ctx).has_value();
	}();
	if (!added || !add.id()) {
		return nullptr;
	}
	deluge::edits::MarkTake mark{TakeKey{.kind = TakeKind::Overdub, .clip = *add.id()},
	                             TakeMark{.serial = std::to_underlying(pass)}};
	deluge::edits::ClaimListing listing{*add.id()};
	if (deluge::edits::apply_in_pass(ctx, mark, pass) != Error::NONE
	    || deluge::edits::apply_in_pass(ctx, listing, pass) != Error::NONE) {
		return nullptr;
	}
	Clip* const overdub = f.song->clipForId(std::to_underlying(*add.id()));
	if (overdub != nullptr) {
		overdub->activeIfNoSolo = true;
	}
	return overdub;
}

} // namespace

// clang-format off
describe take_records("a take's records", ${
	it("stops playback a tempoless take started when its step is undone, and starts it again on redo", _ {
		spec::SongFixture f = spec::make_synth_song();
		fresh();
		playbackHandler.setupPlaybackUsingInternalClock();
		expect(playbackHandler.isInternalClockActive()).to_be_true();
		expect(step_with(*f.song, TakeKind::Playback)).not_().to_be_null();
		expect(actionLogger.revert(BEFORE, false, false)).to_be_true();
		expect(static_cast<int32_t>(playbackHandler.playbackState)).to_equal(0);
		expect(actionLogger.revert(AFTER, false, false)).to_be_true();
		expect(playbackHandler.isInternalClockActive()).to_be_true();
		playbackHandler.endPlayback();
		fresh();
	});

	it("undoes a tempoless take's tempo and its playback in one step, the record mode left", _ {
		spec::SongFixture f = spec::make_synth_song();
		fresh();
		const uint32_t tempo = f.song->getTimePerTimerTickRounded();
		// As a tempoless finish does: the tempo in the take's pass's step, record mode left (the next pass begun),
		// then playback started and marked as the take's pass's
		const deluge::playback::RecordingPass pass = deluge::playback::current_pass();
		deluge::edits::Context ctx{*f.song, f.song->project};
		deluge::edits::SetSongSettings set{[](Song& song) { song.setTempoFromNumSamples(2000.0F); }};
		expect(deluge::edits::apply(ctx, set,
		                            {.type = ActionType::RECORD, .addition = ActionAddition::ALLOWED, .owner = pass}))
		    .to_equal(Error::NONE);
		const uint32_t taken = f.song->getTimePerTimerTickRounded();
		expect(taken).not_().to_equal(tempo);
		playbackHandler.switch_recording_off();
		deluge::edits::MarkTake began{TakeKey{.kind = TakeKind::Playback}, TakeMark{.serial = std::to_underlying(pass)}};
		expect(deluge::edits::apply_in_pass(ctx, began, pass)).to_equal(Error::NONE);
		playbackHandler.setupPlaybackUsingInternalClock();
		expect(actionLogger.firstAction[BEFORE]).not_().to_be_null();
		if (actionLogger.firstAction[BEFORE] != nullptr) {
			expect(actionLogger.firstAction[BEFORE]->nextAction).to_be_null(); // one step: the take's
		}
		expect(actionLogger.revert(BEFORE, false, false)).to_be_true();
		expect(f.song->getTimePerTimerTickRounded()).to_equal(tempo);
		expect(static_cast<int32_t>(playbackHandler.playbackState)).to_equal(0);
		expect(actionLogger.revert(AFTER, false, false)).to_be_true();
		expect(f.song->getTimePerTimerTickRounded()).to_equal(taken);
		expect(playbackHandler.isInternalClockActive()).to_be_true();
		playbackHandler.endPlayback();
		fresh();
	});

	it("leaves playback running on undo when an external clock drives it", _ {
		spec::SongFixture f = spec::make_synth_song();
		fresh();
		expect(step_with(*f.song, TakeKind::Playback)).not_().to_be_null();
		const uint8_t state = playbackHandler.playbackState;
		playbackHandler.playbackState = PLAYBACK_SWITCHED_ON | PLAYBACK_CLOCK_EXTERNAL_ACTIVE;
		expect(actionLogger.revert(BEFORE, false, false)).to_be_true();
		expect(static_cast<int32_t>(playbackHandler.playbackState))
		    .to_equal(PLAYBACK_SWITCHED_ON | PLAYBACK_CLOCK_EXTERNAL_ACTIVE);
		playbackHandler.playbackState = state;
		fresh();
	});

	it("undoes a step holding only take records", _ {
		spec::SongFixture f = spec::make_synth_song();
		fresh();
		Action* step = step_with(*f.song, TakeKind::Playback);
		expect(step).not_().to_be_null();
		actionLogger.drop_newest_step_if_empty();
		expect(actionLogger.firstAction[BEFORE]).to_equal(step);
		expect(actionLogger.revert(BEFORE, false, false)).to_be_true();
		expect(f.song->project.takes.contains(TakeKey{.kind = TakeKind::Playback})).to_be_false();
		if (playbackHandler.playbackState != 0) {
			playbackHandler.endPlayback();
		}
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
		expect(step_with(*f.song, TakeKind::Take, id_of(*f.clip))).not_().to_be_null();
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
		expect(step_with(*f.song, TakeKind::Take, id_of(*f.clip))).not_().to_be_null();
		expect(actionLogger.revert(BEFORE, false, false)).to_be_true();
		expect(f.song->isClipActive(f.clip)).to_be_true();
		fresh();
	});

	it("skips a take record whose clip has gone", _ {
		spec::SongFixture f = spec::make_synth_song();
		fresh();
		f.song->setCurrentClip(nullptr);
		f.clip->activeIfNoSolo = true;
		expect(step_with(*f.song, TakeKind::Take, ClipId{f.clip->id() + 100})).not_().to_be_null();
		expect(step_with(*f.song, TakeKind::Overdub, ClipId{f.clip->id() + 100})).not_().to_be_null();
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
		expect(step_with(*f.song, TakeKind::Overdub, id_of(*f.clip))).not_().to_be_null();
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
		expect(step_with(*f.song, TakeKind::Overdub, id_of(*f.clip))).not_().to_be_null();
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
		expect(step_with(*f.song, TakeKind::Overdub, id_of(*f.clip))).not_().to_be_null();
		expect(actionLogger.revert(BEFORE, false, false)).to_be_true();
		(void)f.clip->output->setActiveClip(nullptr);
		expect(f.clip->output->getActiveClip()).to_be_null();
		expect(actionLogger.revert(AFTER, false, false)).to_be_true();
		expect(f.clip->output->getActiveClip()).to_equal(static_cast<Clip*>(f.clip));
		fresh();
	});

	it("hands an active overdub's launch back to its output's other clip on undo", _ {
		spec::SongFixture f = spec::make_synth_song();
		fresh();
		f.song->setCurrentClip(nullptr);
		f.clip->activeIfNoSolo = false;
		Clip* const overdub = overdub_of(f);
		expect(overdub).not_().to_be_null();
		actionLogger.closeAction(ActionType::RECORD);
		play_session();
		expect(actionLogger.revert(BEFORE, false, false)).to_be_true();
		expect(f.song->clipForId(overdub->id())).to_be_null(); // the step's records took it out
		expect(on_or_starting(*f.song, *f.clip)).to_be_true(); // its output plays its other clip on
		expect(f.clip->output->getActiveClip()).to_equal(static_cast<Clip*>(f.clip));
		stop();
		fresh();
	});

	it("forgets an overdub noted on when the history is wiped", _ {
		spec::SongFixture f = spec::make_synth_song();
		fresh();
		f.clip->activeIfNoSolo = true;
		expect(step_with(*f.song, TakeKind::Overdub, id_of(*f.clip))).not_().to_be_null();
		expect(actionLogger.revert(BEFORE, false, false)).to_be_true();
		expect(f.song->live.takes.overdubs_noted_on()).to_equal(std::size_t{1});
		actionLogger.deleteAllLogs();
		expect(f.song->live.takes.overdubs_noted_on()).to_equal(std::size_t{0});
		fresh();
	});
});
// clang-format on

DELUGE_SPEC(take_records_spec, take_records)
