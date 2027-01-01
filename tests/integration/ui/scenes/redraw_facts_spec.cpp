/// @file
/// @brief Model and playback ask for a redraw by raising dirty facts, whatever the root view is: no call reads the
///        root view or a UI mode to choose what to repaint. Each example drives one site with no UI up (a root view
///        would be the only thing a legacy redraw reached) and reads the facts it raised.

#include "base/notify/dirty_set.h"
#include "definitions_cxx.hpp"
#include "io/midi/mapping_index.h"
#include "io/midi/midi_device_manager.h"
#include "io/midi/midi_transpose.h"
#include "model/action/action.h"
#include "model/action/action_logger.h"
#include "model/clip/instrument_clip.h"
#include "model/drum/drum.h"
#include "model/edits/edit.h"
#include "model/edits/learn_mapping.h"
#include "model/edits/reversible_edit.h"
#include "model/edits/set_song_settings.h"
#include "model/favourite/favourite_manager.h"
#include "model/instrument/kit.h"
#include "model/instrument/midi_instrument.h"
#include "model/model_stack.h"
#include "model/song/song.h"
#include "modulation/action/action_type.h"
#include "playback/mode/playback_mode.h"
#include "playback/mode/session.h"
#include "playback/playback_handler.h"
#include "processing/sound/sound_drum.h"
#include "project/lane_write_scope.h"
#include "project/mapping_table.h"
#include "project/owner_plugin.h"
#include "support/held_gestures.h"
#include "support/midi_live_group.h"

#include "app/hosts.h"
#include "support/song_fixture.h"

#include <cstdint>
#include <utility>

#include "cppspec.hpp"
#include "support/spec_main.h"
import deluge.ui.shell.gesture;

namespace {

namespace notify = deluge::base::notify;
using notify::Dirty;
using notify::DirtySet;
namespace spec = deluge::ui::scenes::spec;

/// @brief The facts raised since the last drain, taken: the accumulator is clear again.
DirtySet drained() {
	return notify::dirty().drain();
}

/// @return 1 when @p fact is in @p set: the matcher's number.
int32_t has(const DirtySet& set, Dirty fact) {
	return set.has(fact) ? 1 : 0;
}

/// @brief A synth song current, no UI open, no facts pending, the playback state as a fresh run has it.
struct Fresh {
	spec::SongFixture fixture;
	explicit Fresh(spec::SongFixture song = spec::make_synth_song()) : fixture(std::move(song)) {
		spec::make_current(fixture.song);
		deluge::app::take_down_uis();
		deluge::ui::scenes::spec::stage({});
		playbackHandler.playbackState = 0;
		playbackHandler.recording = RecordingMode::OFF;
		currentPlaybackMode = &session;
		(void)drained();
	}
	~Fresh() {
		fixture.clip->setArmState(ArmState::OFF);
		playbackHandler.playbackState = 0;
		playbackHandler.recording = RecordingMode::OFF;
		deluge::ui::scenes::spec::stage({});
		(void)drained();
	}
	Fresh(const Fresh&) = delete;
	Fresh& operator=(const Fresh&) = delete;
};

/// @brief The clock running and the session the playback mode, as a session plays.
void play_session() {
	playbackHandler.playbackState = PLAYBACK_SWITCHED_ON | PLAYBACK_CLOCK_INTERNAL_ACTIVE;
	currentPlaybackMode = &session;
}

} // namespace

// clang-format off
describe session_redraws("playback::Session redraws as dirty facts", $ {
	it("asks for the song screen when the launch repeats left change, with a pad held too", _ {
		Fresh f;
		deluge::ui::scenes::spec::stage({deluge::ui::shell::Gesture::ArrangementRowHeld});
		session.showLaunchRepeatsRemaining();
		expect(has(drained(), Dirty::Oled)).to_equal(1);
	});

	it("asks for the song screen when a launch is cancelled", _ {
		Fresh f;
		deluge::ui::scenes::spec::stage({});
		session.launchSchedulingMightNeedCancelling();
		expect(has(drained(), Dirty::Oled)).to_equal(1);
	});

	it("asks for the sidebar and the song screen when arming changes", _ {
		Fresh f;
		session.armingChanged();
		const DirtySet raised = drained();
		expect(has(raised, Dirty::GridSidebar)).to_equal(1);
		expect(has(raised, Dirty::Oled)).to_equal(1);
		expect(has(raised, Dirty::ClipArming)).to_equal(0);
	});

	it("starts the arm flash when arming changes with playback on", _ {
		Fresh f;
		play_session();
		session.armingChanged();
		expect(has(drained(), Dirty::ClipArming)).to_equal(1);
	});

	it("asks for the grid when stopping deletes the pending overdubs", _ {
		Fresh f;
		f.fixture.clip->setArmState(ArmState::ON_TO_RECORD);
		(void)drained();
		(void)session.endPlayback();
		const DirtySet raised = drained();
		expect(has(raised, Dirty::GridMain)).to_equal(1);
		expect(has(raised, Dirty::GridSidebar)).to_equal(1);
	});

	it("asks for the grid when disarming a recording clip deletes its pending overdub", _ {
		Fresh f;
		play_session();
		(void)f.fixture.song->createPendingNextOverdubBelowClip(f.fixture.clip, 0, OverDubType::Normal);
		alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
		(void)f.fixture.clip->beginLinearRecording(
		    setupModelStackWithTimelineCounter(memory, f.fixture.song, f.fixture.clip), 0);
		f.fixture.clip->setArmState(ArmState::ON_NORMAL);
		int32_t index = 0;
		(void)drained();
		session.toggleClipStatus(f.fixture.clip, &index, false, 0);
		f.fixture.clip->abortRecording();
		const DirtySet raised = drained();
		expect(has(raised, Dirty::GridMain)).to_equal(1);
		expect(has(raised, Dirty::GridSidebar)).to_equal(1);
	});

	it("asks for the grid when soloing a clip deletes the pending overdubs", _ {
		Fresh f;
		play_session();
		(void)f.fixture.song->createPendingNextOverdubBelowClip(f.fixture.clip, 0, OverDubType::Normal);
		playbackHandler.playbackState = 0;
		(void)drained();
		session.soloClipAction(f.fixture.clip, false, 0);
		const DirtySet raised = drained();
		expect(has(raised, Dirty::GridMain)).to_equal(1);
		expect(has(raised, Dirty::GridSidebar)).to_equal(1);
	});
});

describe playback_redraws("playback::PlaybackHandler redraws as dirty facts", $ {
	it("asks for the grid when RECORD off deletes the pending overdubs", _ {
		Fresh f;
		play_session();
		playbackHandler.recording = RecordingMode::NORMAL;
		f.fixture.clip->setArmState(ArmState::ON_TO_RECORD);
		(void)drained();
		playbackHandler.recordButtonPressed();
		const DirtySet raised = drained();
		expect(has(raised, Dirty::GridMain)).to_equal(1);
		expect(has(raised, Dirty::GridSidebar)).to_equal(1);
	});

	it("asks for the grid when the loop command deletes the pending overdubs", _ {
		Fresh f;
		play_session();
		f.fixture.clip->setArmState(ArmState::ON_TO_RECORD);
		(void)drained();
		playbackHandler.loopCommand(OverDubType::Normal);
		const DirtySet raised = drained();
		expect(has(raised, Dirty::GridMain)).to_equal(1);
		expect(has(raised, Dirty::GridSidebar)).to_equal(1);
	});

	it("asks for the sidebar when a learned clip toggle runs", _ {
		Fresh f;
		playbackHandler.midiMappingPressed(deluge::project::ClipMuteTarget{.clip_id = 0xFFFFFF}, false);
		expect(has(drained(), Dirty::GridSidebar)).to_equal(1);
	});

	it("asks for the song screen when the arrangement takes over", _ {
		Fresh f;
		deluge::ui::scenes::spec::stage({});
		play_session();
		playbackHandler.switchToArrangement();
		expect(has(drained(), Dirty::Oled)).to_equal(1);
	});
});

describe song_redraws("Song redraws as dirty facts", $ {
	it("asks for the grid when a pending overdub is made below a clip", _ {
		Fresh f;
		play_session();
		(void)f.fixture.song->createPendingNextOverdubBelowClip(f.fixture.clip, 0, OverDubType::Normal);
		const DirtySet raised = drained();
		expect(has(raised, Dirty::GridMain)).to_equal(1);
		expect(has(raised, Dirty::GridSidebar)).to_equal(1);
	});
});

describe undo_redraws("ActionLogger redraws as dirty facts", $ {
	it("asks for the row colours, the grid and the view LEDs when a revert is shown", _ {
		Fresh f;
		deluge::edits::Context ctx{*f.fixture.song, f.fixture.song->project};
		actionLogger.deleteAllLogs();
		deluge::edits::SetSongSettings swing{[](Song& song) { song.setSwingAmount(12); }};
		expect(deluge::edits::apply(ctx, swing,
		                            deluge::edits::StepOpening{.type = ActionType::MISC,
		                                                       .addition = ActionAddition::NOT_ALLOWED,
		                                                       .require_step = true,
		                                                       .from_menu = true}))
		    .to_equal(Error::NONE);
		(void)drained();
		(void)actionLogger.revert(BEFORE, true, false);
		const DirtySet raised = drained();
		expect(has(raised, Dirty::RowColours)).to_equal(1);
		expect(has(raised, Dirty::GridMain)).to_equal(1);
		expect(has(raised, Dirty::GridSidebar)).to_equal(1);
		expect(has(raised, Dirty::ViewLeds)).to_equal(1);
		actionLogger.deleteAllLogs();
	});

	it("raises nothing for a revert that is not shown", _ {
		Fresh f;
		deluge::edits::Context ctx{*f.fixture.song, f.fixture.song->project};
		actionLogger.deleteAllLogs();
		deluge::edits::SetSongSettings swing{[](Song& song) { song.setSwingAmount(12); }};
		expect(deluge::edits::apply(ctx, swing,
		                            deluge::edits::StepOpening{.type = ActionType::MISC,
		                                                       .addition = ActionAddition::NOT_ALLOWED,
		                                                       .require_step = true,
		                                                       .from_menu = true}))
		    .to_equal(Error::NONE);
		(void)drained();
		(void)actionLogger.revert(BEFORE, false, false);
		const DirtySet raised = drained();
		expect(has(raised, Dirty::ViewLeds)).to_equal(0);
		actionLogger.deleteAllLogs();
	});
});

describe instrument_redraws("Instruments redraw as dirty facts", $ {
	it("asks for the sidebar when a learned note mutes a kit row", _ {
		Fresh f{spec::make_kit_song()};
		SoundDrum* const drum = spec::add_drum<SoundDrum>(f.fixture);
		alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
		(void)f.fixture.instrument->setActiveClip(
		    setupModelStackWithTimelineCounter(memory, f.fixture.song, f.fixture.clip), PgmChangeSend::NEVER);
		const deluge::project::MappingTarget mute = deluge::project::DrumMuteTarget{*drum->id()};
		constexpr uint8_t kNote = 40;
		deluge::edits::learnMappingFor({.channel_or_zone = 0, .note_or_cc = kNote}, mute);
		deluge::midi::rebuildMappingIndex(*f.fixture.song);
		(void)drained();
		bool thru = false;
		auto& kit = *static_cast<Kit*>(f.fixture.instrument);
		kit.offerReceivedNote(setupModelStackWithTimelineCounter(memory, f.fixture.song, f.fixture.clip),
		                      deluge::test::group_of(MIDIDeviceManager::dinMIDIPorts), true, 0, kNote, 90, false,
		                      &thru);
		expect(has(drained(), Dirty::GridSidebar)).to_equal(1);
	});

	it("asks for the grid when a learned CC moves the param a MIDI clip's editor shows, and not for another", _ {
		Fresh f{spec::make_midi_song()};
		alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
		(void)f.fixture.instrument->setActiveClip(
		    setupModelStackWithTimelineCounter(memory, f.fixture.song, f.fixture.clip), PgmChangeSend::NEVER);
		f.fixture.clip->selectedParam = deluge::project::midi_cc_param(7);
		auto& midi = *static_cast<MIDIInstrument*>(f.fixture.instrument);
		bool thru = false;
		const auto cc = [&](uint8_t number) {
			(void)drained();
			midi.receivedCC(setupModelStackWithTimelineCounter(memory, f.fixture.song, f.fixture.clip),
			                deluge::test::group_of(MIDIDeviceManager::dinMIDIPorts), MIDIMatchType::CHANNEL, 0, number,
			                100, &thru);
			return drained();
		};
		const DirtySet shown = cc(7);
		expect(has(shown, Dirty::GridMain)).to_equal(1);
		expect(has(shown, Dirty::GridSidebar)).to_equal(1);
		expect(has(cc(8), Dirty::GridMain)).to_equal(0);
	});
});

describe midi_redraws("MIDI transpose and the favourites redraw as dirty facts", $ {
	it("asks for the grid when a transpose note moves the song's key", _ {
		Fresh f;
		{
			const deluge::project::LaneWriteScope seed{deluge::project::LaneWrite::Fresh}; // the spec's seed
			f.fixture.clip->set_in_scale_mode(false); // no clip has rows to move: the song's key is what changes
		}
		MIDITranspose::controlMethod = MIDITransposeControlMethod::CHROMATIC;
		MIDITranspose::doTranspose(true, 62);
		const DirtySet raised = drained();
		expect(has(raised, Dirty::GridMain)).to_equal(1);
		expect(has(raised, Dirty::GridSidebar)).to_equal(1);
	});

	it("tells the browsers when a favourites bank has been applied", _ {
		Fresh f;
		favouritesManager.setCategory("REDRAWFACTS");
		for (int32_t pass = 0; pass < 50 && !favouritesManager.idle(); ++pass) {
			favouritesManager.serviceRoutine();
		}
		expect(has(drained(), Dirty::FavouritesBank)).to_equal(1);
		favouritesManager.close();
		for (int32_t pass = 0; pass < 50 && !favouritesManager.idle(); ++pass) {
			favouritesManager.serviceRoutine();
		}
		(void)drained();
	});
});
// clang-format on

DELUGE_SPEC(redraw_facts_spec, session_redraws, playback_redraws, song_redraws, undo_redraws, instrument_redraws,
            midi_redraws)
