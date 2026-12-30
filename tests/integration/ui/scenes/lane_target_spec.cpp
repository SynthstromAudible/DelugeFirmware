/// @file
/// @brief A lane's resolution as one flat value: its owner typed, and the engine stack it stands for.

#include "app/hosts.h"
#include "definitions_cxx.hpp"
#include "model/action/action_logger.h"
#include "model/clip/instrument_clip.h"
#include "model/drum/midi_drum.h"
#include "model/drum/non_audio_drum.h"
#include "model/edits/edit.h"
#include "model/edits/param_address_for.h"
#include "model/edits/set_cable_polarity.h"
#include "model/edits/set_patch_cable.h"
#include "model/fx/master_channel.h"
#include "model/instrument/kit.h"
#include "model/instrument/non_audio_instrument.h"
#include "model/lane_owner.h"
#include "model/model_stack.h"
#include "model/note/note_row.h"
#include "model/project_bridge/lane_target.h"
#include "model/project_bridge/param_ids.h"
#include "model/project_bridge/param_stack.h"
#include "model/project_bridge/patch_cable_words.h"
#include "model/song/song.h"
#include "modulation/automation/auto_param.h"
#include "modulation/automation/lane_ops.h"
#include "modulation/params/param.h"
#include "modulation/params/param_manager.h"
#include "modulation/patch/patch_cable.h"
#include "modulation/patch/patch_cable_set.h"
#include "playback/move_section.h"
#include "playback/playback_handler.h"
#include "plugin/types/param.h"
#include "processing/audio_output.h"
#include "processing/players/playing_value.h"
#include "processing/sound/sound_drum.h"
#include "processing/sound/sound_instrument.h"
#include "project/lane_write_scope.h"

#include <cstdint>
#include <optional>
#include <variant>

#include "project/param_address.h"
#include "project/while_recording.h"
#include "support/lane_stacks.h"
#include "support/song_fixture.h"

#include "ui/scenes/root_kinds.h"

#include "cppspec.hpp"

import deluge.instruments.classic.patch;

namespace spec = deluge::ui::scenes::spec;
namespace params = deluge::modulation::params;
namespace project = deluge::project;
namespace bridge = deluge::bridge;

namespace {

/// @brief Whether @p a and @p b name the same engine lane, field by field.
bool same_stack(const ModelStackWithAutoParam& a, const ModelStackWithAutoParam& b) {
	return a.song == b.song && a.getTimelineCounterAllowNull() == b.getTimelineCounterAllowNull()
	       && a.noteRowId == b.noteRowId && a.getNoteRowAllowNull() == b.getNoteRowAllowNull() && a.owner == b.owner
	       && a.paramManager == b.paramManager && a.paramCollection == b.paramCollection && a.summary == b.summary
	       && a.kind == b.kind && a.paramId == b.paramId && a.autoParam == b.autoParam;
}

} // namespace

// clang-format off
describe lane_target("a lane target", ${
	context("its owner", _ {
		it("is the sound for a synth, matching the output's own owner", _ {
			spec::SongFixture f = spec::make_synth_song();
			spec::make_current(f.song);
			const bridge::LaneOwner owner = bridge::owner_of(*f.instrument);
			expect(std::holds_alternative<Sound*>(owner)).to_be_true();
			Sound* const sound = static_cast<SoundInstrument*>(f.instrument);
			expect(std::get<Sound*>(owner)).to_equal(sound);
			spec::make_current(nullptr);
		});

		it("is the kit for a kit, and the sound for a sound drum", _ {
			spec::SongFixture f = spec::make_kit_song();
			spec::make_current(f.song);
			auto* drum = spec::add_drum<SoundDrum>(f);
			expect(std::holds_alternative<Kit*>(bridge::owner_of(*f.instrument))).to_be_true();
			expect(std::get<Kit*>(bridge::owner_of(*f.instrument))).to_equal(static_cast<Kit*>(f.instrument));
			expect(std::holds_alternative<Sound*>(bridge::owner_of(*drum))).to_be_true();
			Sound* const drum_sound = drum;
			expect(std::get<Sound*>(bridge::owner_of(*drum))).to_equal(drum_sound);
			spec::make_current(nullptr);
		});

		it("is the non-audio drum for a MIDI drum", _ {
			spec::SongFixture f = spec::make_kit_song();
			spec::make_current(f.song);
			auto* drum = spec::add_drum<MIDIDrum>(f);
			expect(std::holds_alternative<NonAudioDrum*>(bridge::owner_of(*drum))).to_be_true();
			NonAudioDrum* const non_audio = drum;
			expect(std::get<NonAudioDrum*>(bridge::owner_of(*drum))).to_equal(non_audio);
			spec::make_current(nullptr);
		});

		it("is the non-audio instrument for MIDI and CV tracks, and the output for an audio track", _ {
			spec::SongFixture midi = spec::make_midi_song();
			spec::make_current(midi.song);
			expect(std::holds_alternative<NonAudioInstrument*>(bridge::owner_of(*midi.instrument))).to_be_true();
			spec::make_current(nullptr);
			spec::SongFixture cv = spec::make_cv_song();
			spec::make_current(cv.song);
			expect(std::holds_alternative<NonAudioInstrument*>(bridge::owner_of(*cv.instrument))).to_be_true();
			spec::make_current(nullptr);
			spec::AudioSongFixture audio = spec::make_audio_clip_song();
			spec::make_current(audio.song);
			expect(std::holds_alternative<AudioOutput*>(bridge::owner_of(*audio.output))).to_be_true();
			spec::make_current(nullptr);
		});
	});

	context("as a stack", _ {
		it("stands for the stack it was taken from", _ {
			spec::SongFixture f = spec::make_synth_song();
			spec::make_current(f.song);
			alignas(ModelStackWithAutoParam) char a[MODEL_STACK_MAX_SIZE];
			alignas(ModelStackWithAutoParam) char b[MODEL_STACK_MAX_SIZE];
			ModelStackWithAutoParam* original =
			    setupModelStackWithThreeMainThingsButNoNoteRow(a, f.song, deluge::model::owner_of(*f.instrument), f.clip,
			                                                   &f.clip->paramManager)
			        ->getPatchedAutoParamFromId(params::LOCAL_LPF_FREQ);
			const bridge::LaneTarget target =
			    bridge::target_of(*original, std::nullopt);
			expect(same_stack(*original, *bridge::stack_of(target, b))).to_be_true();
			spec::make_current(nullptr);
		});

		it("carries its collection's param kind", _ {
			spec::SongFixture f = spec::make_synth_song();
			spec::make_current(f.song);
			alignas(ModelStackWithAutoParam) char a[MODEL_STACK_MAX_SIZE];
			ModelStackWithThreeMainThings* owner = setupModelStackWithThreeMainThingsButNoNoteRow(
			    a, f.song, deluge::model::owner_of(*f.instrument), f.clip, &f.clip->paramManager);
			ModelStackWithAutoParam* patched = owner->getPatchedAutoParamFromId(params::LOCAL_LPF_FREQ);
			expect(int(bridge::target_of(*patched, std::nullopt).kind)).to_equal(int(params::Kind::Patched));
			ModelStackWithAutoParam* unpatched = owner->getUnpatchedAutoParamFromId(params::UNPATCHED_STUTTER_RATE);
			expect(int(unpatched->kind)).to_equal(int(params::Kind::UnpatchedSound), "the stack's own kind");
			expect(int(bridge::target_of(*unpatched, std::nullopt).kind)).to_equal(int(params::Kind::UnpatchedSound));
			spec::make_current(nullptr);
		});

		it("reads the lane's store where its stack reads it", _ {
			spec::SongFixture f = spec::make_synth_song();
			spec::make_current(f.song);
			alignas(ModelStackWithAutoParam) char a[MODEL_STACK_MAX_SIZE];
			ModelStackWithAutoParam* stack =
			    setupModelStackWithThreeMainThingsButNoNoteRow(a, f.song, deluge::model::owner_of(*f.instrument),
			                                                   f.clip, &f.clip->paramManager)
			        ->getPatchedAutoParamFromId(params::LOCAL_LPF_FREQ);
			deluge::project::DocAutoParam* expected = stack->doc();
			expect(expected).not_().to_be_null();
			expect(bridge::doc_of(bridge::target_of(*stack, std::nullopt))).to_equal(expected);
			spec::make_current(nullptr);
		});

		it("reads the lane's store where its stack reads it inside a playhead move", _ {
			spec::SongFixture f = spec::make_synth_song();
			spec::make_current(f.song);
			alignas(ModelStackWithAutoParam) char a[MODEL_STACK_MAX_SIZE];
			ModelStackWithAutoParam* stack =
			    setupModelStackWithThreeMainThingsButNoNoteRow(a, f.song, deluge::model::owner_of(*f.instrument),
			                                                   f.clip, &f.clip->paramManager)
			        ->getPatchedAutoParamFromId(params::LOCAL_LPF_FREQ);
			(void)stack->doc(); // the lane is in the tree before the move
			{
				deluge::playback::MoveEffects::Scope move;
				expect(deluge::playback::MoveEffects::collecting()).to_be_true();
				deluge::project::DocAutoParam* expected = stack->doc();
				expect(expected).not_().to_be_null();
				expect(bridge::doc_of(bridge::target_of(*stack, std::nullopt))).to_equal(expected);
			}
			spec::make_current(nullptr);
		});
	});
	context("resolved by address", _ {
		it("names what param_stack_at names, for a synth's param in its clip", _ {
			spec::SongFixture f = spec::make_synth_song();
			spec::make_current(f.song);
			const project::ParamAddress address = bridge::addressOf(
			    project::OwnerId::instrument(*f.instrument->id()), params::Kind::Patched, params::LOCAL_LPF_FREQ,
			    f.clip->id());
			alignas(ModelStackWithAutoParam) char a[MODEL_STACK_MAX_SIZE];
			alignas(ModelStackWithAutoParam) char b[MODEL_STACK_MAX_SIZE];
			const std::optional<bridge::LaneTarget> lane = bridge::lane_at(*f.song, address);
			expect(lane.has_value()).to_be_true();
			if (lane) {
				ModelStackWithAutoParam* original = deluge::test::param_stack_at(*f.song, address, a);
				expect(std::holds_alternative<Sound*>(lane->owner)).to_be_true();
				expect(std::get<Sound*>(lane->owner)).to_equal(std::get<Sound*>(original->owner));
				expect(same_stack(*original, *bridge::stack_of(*lane, b))).to_be_true();
			}
			spec::make_current(nullptr);
		});

		it("names the song's own param, owned by the master channel", _ {
			spec::SongFixture f = spec::make_synth_song();
			spec::make_current(f.song);
			const project::ParamAddress address =
			    bridge::addressOf(project::OwnerId::song(), params::Kind::UnpatchedGlobal, params::UNPATCHED_VOLUME);
			const std::optional<bridge::LaneTarget> lane = bridge::lane_at(*f.song, address);
			expect(lane.has_value()).to_be_true();
			if (lane) {
				expect(std::holds_alternative<deluge::model::MasterChannel*>(lane->owner)).to_be_true();
				expect(lane->timeline).to_equal(static_cast<TimelineCounter*>(f.song));
			}
			spec::make_current(nullptr);
		});

		it("names a sound drum's param in its row, owned by the drum's sound", _ {
			spec::SongFixture f = spec::make_kit_song();
			spec::make_current(f.song);
			auto* drum = spec::add_drum<SoundDrum>(f);
			const project::ParamAddress address = bridge::addressOf(
			    project::OwnerId::drum(*drum->id()), params::Kind::Patched, params::LOCAL_LPF_FREQ, f.clip->id());
			alignas(ModelStackWithAutoParam) char a[MODEL_STACK_MAX_SIZE];
			alignas(ModelStackWithAutoParam) char b[MODEL_STACK_MAX_SIZE];
			const std::optional<bridge::LaneTarget> lane = bridge::lane_exact(*f.song, address);
			expect(lane.has_value()).to_be_true();
			if (lane) {
				expect(lane->note_row).not_().to_be_null();
				expect(std::get<Sound*>(lane->owner)).to_equal(static_cast<Sound*>(drum));
				expect(same_stack(*deluge::test::param_stack_exact(*f.song, address, a), *bridge::stack_of(*lane, b)))
				    .to_be_true();
			}
			spec::make_current(nullptr);
		});

		it("names a MIDI clip's CC lane, made for a write, owned by the MIDI instrument", _ {
			spec::SongFixture f = spec::make_midi_song();
			spec::make_current(f.song);
			project::ParamAddress address{.owner = project::OwnerId::clip(f.clip->id()),
			                              .space = project::ParamSpace::MIDI_CC,
			                              .id = deluge::plugin::ParamId{74}};
			const std::optional<bridge::LaneTarget> lane = bridge::lane_for_write(*f.song, address);
			expect(lane.has_value()).to_be_true();
			if (lane) {
				expect(lane->auto_param).not_().to_be_null();
				expect(std::holds_alternative<NonAudioInstrument*>(lane->owner)).to_be_true();
			}
			spec::make_current(nullptr);
		});

		it("finds nothing for an owner the song does not hold", _ {
			spec::SongFixture f = spec::make_synth_song();
			spec::make_current(f.song);
			const project::ParamAddress address = bridge::addressOf(
			    project::OwnerId::instrument(0xFFFF'FFF0U), params::Kind::Patched, params::LOCAL_LPF_FREQ,
			    f.clip->id());
			expect(bridge::lane_at(*f.song, address).has_value()).to_be_false();
			spec::make_current(nullptr);
		});
	});
	context("an undone param edit", _ {
		it("swaps the lane's state back through its target", _ {
			spec::SongFixture f = spec::make_synth_song();
			spec::make_current(f.song);
			const project::ParamAddress address = bridge::addressOf(
			    project::OwnerId::instrument(*f.instrument->id()), params::Kind::Patched, params::LOCAL_LPF_FREQ,
			    f.clip->id());
			const std::optional<bridge::LaneTarget> lane = bridge::lane_exact(*f.song, address);
			expect(lane.has_value()).to_be_true();
			if (lane) {
				const int32_t before = deluge::players::shownValue(*lane->collection, lane->param_id);
				AutoParamState state;
				state.value = before + 1000;
				state.clip_offset = before + 1000;
				{
					const deluge::project::LaneWriteScope undo{deluge::project::LaneWrite::Undo};
					deluge::automation::swap_state(*lane, &state);
				}
				expect(deluge::players::shownValue(*lane->collection, lane->param_id)).to_equal(before + 1000);
				{
					const deluge::project::LaneWriteScope undo{deluge::project::LaneWrite::Undo};
					deluge::automation::swap_state(*lane, &state);
				}
				expect(deluge::players::shownValue(*lane->collection, lane->param_id)).to_equal(before);
			}
			spec::make_current(nullptr);
		});
	});
	context("a cable's polarity", _ {
		it("flips on a sound drum's cable by address, and undo flips it back", _ {
			spec::SongFixture f = spec::make_kit_song();
			spec::make_current(f.song);
			auto* drum = spec::add_drum<SoundDrum>(f);
			const deluge::instruments::classic::patch::CableTarget pitch =
			    deluge::instruments::classic::patch::CableTarget::param(static_cast<uint8_t>(params::LOCAL_PITCH_ADJUST));
			const project::ParamAddress address{.owner = project::OwnerId::drum(*drum->id()),
			                                    .space = project::ParamSpace::ENGINE,
			                                    .id = bridge::cable_depth(PatchSource::LfoGlobal1, pitch),
			                                    .clip_id = f.clip->id()};
			deluge::edits::Context ctx{*f.song, f.song->project};
			deluge::edits::SetPatchCable made{address, 0x01000000, Polarity::Bipolar, deluge::project::WhileRecording::Record};
			expect(deluge::edits::apply(ctx, made)).to_equal(Error::NONE);
			deluge::app::change_root(deluge::ui::scenes::root_kind::kSession); // an undo step opens only with a view as the current UI
			actionLogger.deleteAllLogs();
			deluge::edits::SetCablePolarity flip{address, Polarity::Unipolar};
			expect(deluge::edits::apply(ctx, flip)).to_equal(Error::NONE);
			PatchCableSet& set = *f.clip->getNoteRowForDrum(drum)->paramManager.getPatchCableSet();
			const uint8_t index = set.getPatchCableIndex(PatchSource::LfoGlobal1, pitch);
			expect(index).not_().to_equal(uint8_t{255});
			if (index != 255) {
				expect(set.patchCables[index].polarity).to_equal(Polarity::Unipolar);
				expect(actionLogger.revert(BEFORE, false, false)).to_be_true();
				const uint8_t after = set.getPatchCableIndex(PatchSource::LfoGlobal1, pitch);
				expect(after).not_().to_equal(uint8_t{255});
				if (after != 255) {
					expect(set.patchCables[after].polarity).to_equal(Polarity::Bipolar);
				}
			}
			actionLogger.deleteAllLogs();
			deluge::app::take_down_uis();
			spec::make_current(nullptr);
		});
	});
	context("an owner made while the song plays", _ {
		it("has its id before any of its params is touched", _ {
			spec::SongFixture f = spec::make_kit_song();
			spec::make_current(f.song);
			auto* drum = spec::add_drum<SoundDrum>(f);
			expect(drum->id().has_value()).to_be_true();
			expect(f.instrument->id().has_value()).to_be_true();
			const uint32_t misses = deluge::edits::lazyIdMisses;
			if (drum->id()) {
				alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
				const project::ParamAddress address = bridge::addressOf(
				    project::OwnerId::drum(*drum->id()), params::Kind::Patched, params::LOCAL_LPF_FREQ, f.clip->id());
				ModelStackWithAutoParam* stack = deluge::test::param_stack_exact(*f.song, address, memory);
				expect(stack).not_().to_be_null();
				if (stack != nullptr) {
					expect(stack->doc()).not_().to_be_null();
				}
			}
			expect(deluge::edits::lazyIdMisses).to_equal(misses);
			spec::make_current(nullptr);
		});
	});

	context("its timing", _ {
		it("reads what the stack reads, for a clip's lane", _ {
			spec::SongFixture f = spec::make_synth_song();
			spec::make_current(f.song);
			alignas(ModelStackWithAutoParam) char a[MODEL_STACK_MAX_SIZE];
			ModelStackWithAutoParam* stack =
			    setupModelStackWithThreeMainThingsButNoNoteRow(a, f.song, deluge::model::owner_of(*f.instrument),
			                                                   f.clip, &f.clip->paramManager)
			        ->getPatchedAutoParamFromId(params::LOCAL_LPF_FREQ);
			const bridge::LaneTiming timing = bridge::lane_timing(bridge::target_of(*stack, std::nullopt));
			expect(timing.loop_length).to_equal(stack->getLoopLength());
			expect(timing.loop_length).not_().to_equal(0, "the fixture's clip has a length");
			expect(timing.recording_linearly).to_equal(f.clip->getCurrentlyRecordingLinearly());
			expect(timing.backtracking_could_loop_back).to_equal(f.clip->backtrackingCouldLoopBackToEnd());
			spec::make_current(nullptr);
		});

		it("reads the clock's facts only while the clock runs", _ {
			spec::SongFixture f = spec::make_synth_song();
			spec::make_current(f.song);
			alignas(ModelStackWithAutoParam) char a[MODEL_STACK_MAX_SIZE];
			ModelStackWithAutoParam* stack =
			    setupModelStackWithThreeMainThingsButNoNoteRow(a, f.song, deluge::model::owner_of(*f.instrument),
			                                                   f.clip, &f.clip->paramManager)
			        ->getPatchedAutoParamFromId(params::LOCAL_LPF_FREQ);
			const uint8_t saved = playbackHandler.playbackState;
			playbackHandler.playbackState = PLAYBACK_SWITCHED_ON | PLAYBACK_CLOCK_INTERNAL_ACTIVE;
			const bridge::LaneTiming running = bridge::lane_timing(bridge::target_of(*stack, std::nullopt));
			expect(running.live_pos).to_equal(stack->getLivePos());
			expect(running.cut_pos).to_equal(stack->getPosAtWhichPlaybackWillCut());
			expect(running.reversed).to_equal(stack->isCurrentlyPlayingReversed());
			playbackHandler.playbackState = 0;
			const bridge::LaneTiming stopped = bridge::lane_timing(bridge::target_of(*stack, std::nullopt));
			expect(stopped.cut_pos).to_equal(0, "no clock, no cut");
			playbackHandler.playbackState = saved;
			spec::make_current(nullptr);
		});

		it("reads a row's own loop length, and the clip's reversed playback", _ {
			spec::SongFixture f = spec::make_kit_song();
			spec::make_current(f.song);
			auto* drum = spec::add_drum<SoundDrum>(f);
			const project::ParamAddress address = bridge::addressOf(
			    project::OwnerId::drum(*drum->id()), params::Kind::Patched, params::LOCAL_LPF_FREQ, f.clip->id());
			const std::optional<bridge::LaneTarget> lane = bridge::lane_exact(*f.song, address);
			expect(lane.has_value()).to_be_true();
			if (lane && lane->note_row != nullptr) {
				const int32_t rowLength = f.clip->loopLength() / 2;
				expect(rowLength).not_().to_equal(f.clip->loopLength(), "the row's length differs from its clip's");
				lane->note_row->setLoopLengthIfIndependent(rowLength);
				expect(bridge::lane_timing(*lane).loop_length).to_equal(rowLength);
				lane->note_row->setLoopLengthIfIndependent(0);
				expect(bridge::lane_timing(*lane).loop_length).to_equal(f.clip->loopLength(), "the clip's, once obeyed");
				const uint8_t saved = playbackHandler.playbackState;
				playbackHandler.playbackState = PLAYBACK_SWITCHED_ON | PLAYBACK_CLOCK_INTERNAL_ACTIVE;
				f.clip->currentlyPlayingReversed = true;
				expect(bridge::lane_timing(*lane).reversed).to_be_true();
				f.clip->currentlyPlayingReversed = false;
				expect(bridge::lane_timing(*lane).reversed).to_be_false();
				playbackHandler.playbackState = saved;
			}
			spec::make_current(nullptr);
		});

		it("has none for a lane with no timeline", _ {
			bridge::LaneTarget lane{};
			const bridge::LaneTiming timing = bridge::lane_timing(lane);
			expect(timing.loop_length).to_equal(0);
		});
	});
});
// clang-format on

CPPSPEC_SPEC(lane_target)
