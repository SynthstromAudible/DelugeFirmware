// A param is set, and its automation cleared, by its address: the Edit finds the engine's param itself, on every owner
// a menu edits (a synth, a kit row, a kit's own effects, an audio clip, the song), including an owner never saved. The
// address the bridge resolves is the address the engine's own stack names, a write lands in the engine and in the
// record, a turn while recording records automation, and an address naming nothing is refused. Their undo steps are
// edit-substrate's (an Action opens only with a UI on the hierarchy).

#include "app/hosts.h"
#include "definitions.h"
#include "definitions_cxx.hpp"
#include "model/action/action_logger.h"
#include "model/clip/audio_clip.h"
#include "model/clip/instrument_clip.h"
#include "model/edits/clear_clip.h"
#include "model/edits/clear_song_automation.h"
#include "model/edits/delete_param_automation.h"
#include "model/edits/edit.h"
#include "model/edits/param_address_for.h"
#include "model/edits/reversible_edit.h"
#include "model/edits/set_param_value.h"
#include "model/edits/write_recorder.h"
#include "model/instrument/kit.h"
#include "model/instrument/midi_instrument.h"
#include "model/lane_owner.h"
#include "model/model_stack.h"
#include "model/project_bridge/lane_target.h"
#include "model/project_bridge/param_ids.h"
#include "model/project_bridge/param_stack.h"
#include "model/project_bridge/patch_cable_words.h"
#include "model/song/song.h"
#include "modulation/automation/auto_param.h"
#include "modulation/automation/lane_ops.h"
#include "modulation/automation/record_events.h"
#include "modulation/params/param.h"
#include "modulation/params/param_manager.h"
#include "modulation/patch/patch_cable.h"
#include "modulation/patch/patch_cable_set.h"
#include "playback/playback_handler.h"
#include "ports/session_root.h"
#include "processing/engines/audio_engine.h"
#include "processing/players/playing_value.h"
#include "processing/sound/sound_drum.h"
#include "processing/sound/sound_instrument.h"
#include "project/baselines.h"
#include "project/owner_key.h"
#include "project/param_address.h"

#include "project/param_automation.h"
#include "project/while_recording.h"
#include "support/lane_stacks.h"
#include "support/song_fixture.h"

#include <cstdint>
#include <optional>
#include <vector>

#include "ui/scenes/root_kinds.h"

#include "cppspec.hpp"

import deluge.instruments.classic.patch;

using namespace deluge::ui::scenes;
using deluge::project::OwnerId;
using deluge::project::ParamAddress;
using deluge::project::ParamSpace;
namespace params = deluge::modulation::params;

namespace {

ParamAddress address_of(OwnerId owner, params::Kind kind, int32_t index, std::optional<uint32_t> clip_id) {
	return {
	    .owner = owner, .space = ParamSpace::ENGINE, .id = deluge::bridge::paramIdOf(kind, index), .clip_id = clip_id};
}

/// The value the engine's param at @p address plays, or nullopt where the bridge finds none.
std::optional<int32_t> engine_value(Song& song, const ParamAddress& address) {
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithAutoParam* stack = deluge::test::param_stack_at(song, address, memory);
	return stack != nullptr && stack->autoParam != nullptr ? std::optional{deluge::players::shownValue(*stack)}
	                                                       : std::nullopt;
}

/// Whether the stack the bridge builds for @p address names that address again.
bool round_trips(Song& song, const ParamAddress& address) {
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithAutoParam* stack = deluge::test::param_stack_at(song, address, memory);
	if (stack == nullptr) {
		return false;
	}
	const std::optional<ParamAddress> named = deluge::edits::addressFor(*stack);
	return named && named->owner == address.owner && named->space == address.space && named->id == address.id
	       && named->clip_id == address.clip_id;
}

Error set(Song& song, const ParamAddress& address, int32_t value, int32_t pos = 0, int32_t length = 0) {
	deluge::edits::Context ctx{song, song.project};
	deluge::edits::SetParamValue edit{address, value, deluge::project::WhileRecording::Record, pos, length};
	return deluge::edits::apply(ctx, edit);
}

/// Whether a write of a value away from the current one lands in the engine and the record at @p address.
bool lands(Song& song, const ParamAddress& address) {
	const std::optional<int32_t> before = engine_value(song, address);
	if (!before) {
		return false;
	}
	const int32_t wanted = *before == 0x10000000 ? 0x20000000 : 0x10000000;
	if (set(song, address, wanted) != Error::NONE || engine_value(song, address) != wanted) {
		return false;
	}
	const deluge::project::DocAutoParam* record = song.project.resolve_param(address, deluge::edits::recorder());
	return record == nullptr || base_value(deluge::project::baseline_for(song.project, address), *record) == wanted;
}

/// The stack naming the cable from @p source to @p destination on @p owner, found (or, with @p create, made) the way
/// main's menu reaches it.
ModelStackWithAutoParam* legacy_cable(Song& song, Clip* clip, deluge::model::LaneOwner owner,
                                      ParamManagerForTimeline* manager, int32_t note_row_index, NoteRow* row,
                                      PatchSource source, int32_t destination, bool create, void* memory) {
	ModelStackWithThreeMainThings* stack =
	    setupModelStackWithThreeMainThingsIncludingNoteRow(memory, &song, clip, note_row_index, row, owner, manager);
	ParamCollectionSummary* summary = manager->getPatchCableSetSummary();
	deluge::instruments::classic::patch::CableTarget descriptor =
	    deluge::instruments::classic::patch::CableTarget::param(destination);
	ModelStackWithParamId* with_id =
	    stack->addParamCollectionSummary(summary)->addParamId(PatchCableSet::getParamId(descriptor, source));
	return summary->paramCollection->getAutoParamFromId(with_id, create);
}

/// The address of @p owner's cable from @p source to @p destination in @p clip.
ParamAddress cable_address(OwnerId owner, PatchSource source, int32_t destination, uint32_t clip) {
	deluge::instruments::classic::patch::CableTarget descriptor =
	    deluge::instruments::classic::patch::CableTarget::param(destination);
	return {.owner = owner,
	        .space = ParamSpace::ENGINE,
	        .id = deluge::bridge::cable_depth(source, descriptor),
	        .clip_id = clip};
}

/// Whether the bridge finds, at @p stack's own address, the AutoParam @p stack names.
bool finds_again(Song& song, const ModelStackWithAutoParam& stack) {
	const std::optional<ParamAddress> address = deluge::edits::addressFor(stack);
	if (!address) {
		return false;
	}
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithAutoParam* found = deluge::test::param_stack_at(song, *address, memory);
	return found != nullptr && found->autoParam == stack.autoParam;
}

/// Whether @p lane's address finds the same lane again.
bool finds_again(Song& song, const deluge::bridge::LaneTarget& lane) {
	const std::optional<ParamAddress> address = deluge::edits::addressFor(lane);
	const std::optional<deluge::bridge::LaneTarget> found =
	    address ? deluge::bridge::lane_at(song, *address) : std::nullopt;
	return found && found->auto_param == lane.auto_param;
}

constexpr int32_t kEarly = 0x30000000; // what a lane's automation plays over its first region (a cable's depth too)
constexpr int32_t kLate = 0x20000000;  // and over its second
constexpr int32_t kClip = 0x10000000;  // the clip value under the two, which the writes keep (#5425)

/// The model's lane at @p address, as the resolver finds it; nullptr where it finds none.
const deluge::project::DocAutoParam* model_lane(Song& song, const ParamAddress& address) {
	const std::optional<deluge::bridge::LaneTarget> lane = deluge::bridge::lane_at(song, address);
	return lane && lane->auto_param != nullptr ? deluge::bridge::doc_of(*lane) : nullptr;
}

/// Gives the lane at @p address the clip value kClip, automates it with two regions, kEarly over ticks 0-24 and kLate
/// over 48-72, then puts its set at tick 4 as a seek or grab does. Whether it then shows kEarly over the clip value
/// kClip.
bool automate_and_position(Song& song, const ParamAddress& address) {
	if (set(song, address, kClip) != Error::NONE || set(song, address, kEarly, 0, 24) != Error::NONE
	    || set(song, address, kLate, 48, 24) != Error::NONE) {
		return false;
	}
	const std::optional<deluge::bridge::LaneTarget> found = deluge::bridge::lane_at(song, address);
	if (!found || found->auto_param == nullptr) {
		return false;
	}
	deluge::automation::set_play_pos(*found, 4, deluge::automation::loop_length_of(*found), false);
	const deluge::project::DocAutoParam* lane = model_lane(song, address);
	return lane != nullptr && !lane->nodes().empty()
	       && base_value(deluge::project::baseline_for(song.project, address), *lane) == kClip
	       && engine_value(song, address) == kEarly;
}

/// Whether the lane at @p address is unautomated and both the model's base and the value shown are @p shown.
bool shows_as_base(Song& song, const ParamAddress& address, int32_t shown) {
	const deluge::project::DocAutoParam* lane = model_lane(song, address);
	return lane != nullptr && lane->nodes().empty()
	       && base_value(deluge::project::baseline_for(song.project, address), *lane) == shown
	       && engine_value(song, address) == shown;
}

/// The address of the cable from @p source to @p destination on @p synth's sound, made where it is missing.
std::optional<ParamAddress> made_cable(spec::SongFixture& synth, PatchSource source, int32_t destination) {
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithAutoParam* cable =
	    legacy_cable(*synth.song, synth.clip, static_cast<SoundInstrument*>(synth.instrument),
		             &synth.clip->paramManager, 0, nullptr, source, destination, true, memory);
	return cable != nullptr && cable->autoParam != nullptr ? deluge::edits::addressFor(*cable) : std::nullopt;
}

/// Clears the lane at @p address by the Edit the views make.
Error clear(Song& song, const ParamAddress& address) {
	deluge::edits::Context ctx{song, song.project};
	deluge::edits::DeleteParamAutomation edit{address};
	return deluge::edits::apply(ctx, edit);
}

/// The address of @p midi's lane for CC @p cc in @p clip, as the input routing finds it.
std::optional<ParamAddress> midi_cc_address(spec::SongFixture& f, int32_t cc) {
	auto* midi = static_cast<MIDIInstrument*>(f.instrument);
	const deluge::project::OwnerKey key{.owner = OwnerId::clip(f.clip->id())};
	const std::optional<deluge::bridge::LaneTarget> lane = midi->learnedLaneFor(*f.song, key, cc, true);
	return lane && lane->auto_param != nullptr ? deluge::edits::addressFor(*lane) : std::nullopt;
}

} // namespace

// clang-format off
describe param_by_address("a param set by its address", ${
	it("resolves and writes a synth's patched param and its sound's unpatched one", _ {
		spec::SongFixture f = spec::make_synth_song();
		const OwnerId synth = OwnerId::instrument(*f.instrument->id());
		const ParamAddress lpf = address_of(synth, params::Kind::Patched, params::LOCAL_LPF_FREQ, f.clip->id());
		const ParamAddress bass = address_of(synth, params::Kind::UnpatchedSound, params::UNPATCHED_BASS, f.clip->id());
		expect(round_trips(*f.song, lpf)).to_be_true();
		expect(round_trips(*f.song, bass)).to_be_true();
		expect(lands(*f.song, lpf)).to_be_true();
		expect(lands(*f.song, bass)).to_be_true();
	});

	it("resolves and writes a kit row's param on its note row", _ {
		spec::SongFixture f = spec::make_kit_song();
		auto* drum = spec::add_drum<SoundDrum>(f);
		const ParamAddress lpf =
		    address_of(OwnerId::drum(*drum->id()), params::Kind::Patched, params::LOCAL_LPF_FREQ, f.clip->id());
		expect(round_trips(*f.song, lpf)).to_be_true();
		expect(lands(*f.song, lpf)).to_be_true();
	});

	it("resolves and writes a kit's own effects param, an audio clip's and the song's", _ {
		spec::SongFixture kit = spec::make_kit_song();
		const ParamAddress kit_lpf = address_of(OwnerId::instrument(*kit.instrument->id()),
		                                        params::Kind::UnpatchedGlobal, params::UNPATCHED_LPF_FREQ, kit.clip->id());
		expect(round_trips(*kit.song, kit_lpf)).to_be_true();
		expect(lands(*kit.song, kit_lpf)).to_be_true();

		spec::AudioSongFixture audio = spec::make_audio_clip_song();
		const ParamAddress audio_lpf =
		    address_of(OwnerId::clip(audio.clip->id()), params::Kind::UnpatchedGlobal, params::UNPATCHED_LPF_FREQ,
		               std::nullopt);
		expect(round_trips(*audio.song, audio_lpf)).to_be_true();
		expect(lands(*audio.song, audio_lpf)).to_be_true();

		const ParamAddress song_lpf =
		    address_of(OwnerId::song(), params::Kind::UnpatchedGlobal, params::UNPATCHED_LPF_FREQ, std::nullopt);
		expect(round_trips(*kit.song, song_lpf)).to_be_true();
		expect(lands(*kit.song, song_lpf)).to_be_true();
	});

	it("writes an owner made this session and never saved, without the bridge's fallback", _ {
		spec::SongFixture f = spec::make_synth_song();
#if ALPHA_OR_BETA_VERSION
		const uint32_t fallbacks = deluge::edits::docFallbackHits;
#endif
		const ParamAddress lpf = address_of(OwnerId::instrument(*f.instrument->id()), params::Kind::Patched,
		                                    params::LOCAL_LPF_FREQ, f.clip->id());
		expect(lands(*f.song, lpf)).to_be_true();
#if ALPHA_OR_BETA_VERSION
		expect(deluge::edits::docFallbackHits).to_equal(fallbacks);
#endif
	});

	it("raises the reverb's recompute after a sidechain shape write", _ {
		spec::SongFixture f = spec::make_synth_song();
		AudioEngine::mustUpdateReverbParamsBeforeNextRender = false;
		const ParamAddress shape = address_of(OwnerId::instrument(*f.instrument->id()), params::Kind::UnpatchedSound,
		                                      params::UNPATCHED_SIDECHAIN_SHAPE, f.clip->id());
		expect(set(*f.song, shape, 0x30000000)).to_equal(Error::NONE);
		expect(AudioEngine::mustUpdateReverbParamsBeforeNextRender.load()).to_be_true();
	});

	it("records automation for a turn while recording", _ {
		spec::SongFixture f = spec::make_synth_song();
		actionLogger.deleteAllLogs();
		const ParamAddress lpf = address_of(OwnerId::instrument(*f.instrument->id()), params::Kind::Patched,
		                                    params::LOCAL_LPF_FREQ, f.clip->id());
		const auto recording = playbackHandler.recording;
		const auto state = playbackHandler.playbackState;
		const bool armed = f.clip->armedForRecording;
		playbackHandler.recording = RecordingMode::NORMAL;
		playbackHandler.playbackState = PLAYBACK_CLOCK_INTERNAL_ACTIVE;
		f.clip->armedForRecording = true;
		f.song->setCurrentClip(f.clip);
		const Error error = set(*f.song, lpf, 0x18000000);
		deluge::modulation::applyRecordEvents(*f.song); // the render's next block writes the recorded value
		deluge::modulation::commitBeforeJob(*f.song);   // and the next job's commit carries it into the model
		playbackHandler.recording = recording;
		playbackHandler.playbackState = state;
		f.clip->armedForRecording = armed;
		expect(error).to_equal(Error::NONE);
		const deluge::project::DocAutoParam* record = f.song->project.resolve_param(lpf, deluge::edits::recorder());
		expect(record).not_().to_be_null();
		if (record != nullptr) {
			expect(record->nodes().empty()).to_be_false();
		}
	});

	it("clears a param's automation by its address", _ {
		spec::SongFixture f = spec::make_synth_song();
		const ParamAddress lpf = address_of(OwnerId::instrument(*f.instrument->id()), params::Kind::Patched,
		                                    params::LOCAL_LPF_FREQ, f.clip->id());
		expect(set(*f.song, lpf, 0x18000000, 0, 48)).to_equal(Error::NONE); // a region: automation
		const deluge::project::DocAutoParam* record = f.song->project.resolve_param(lpf, deluge::edits::recorder());
		expect(record).not_().to_be_null();
		if (record != nullptr) {
			expect(record->nodes().empty()).to_be_false();
		}
		deluge::edits::Context ctx{*f.song, f.song->project};
		deluge::edits::DeleteParamAutomation clear{lpf};
		expect(deluge::edits::apply(ctx, clear)).to_equal(Error::NONE);
		expect(f.song->project.resolve_param(lpf, deluge::edits::recorder())->nodes().empty()).to_be_true();
	});

	// #5425's layered editing: a clear reveals the clip value under the curve (here kClip, which the region writes over
	// it kept), where legacy kept the value the lane showed
	it("reveals the clip value under a lane's automation when it is cleared, on every owner", _ {
		spec::SongFixture synth = spec::make_synth_song();
		spec::SongFixture kit = spec::make_kit_song();
		auto* drum = spec::add_drum<SoundDrum>(kit);
		spec::SongFixture midi = spec::make_midi_song();
		const OwnerId sound = OwnerId::instrument(*synth.instrument->id());
		const std::optional<ParamAddress> cc = midi_cc_address(midi, 74);
		expect(cc.has_value()).to_be_true();
		struct Lane {
			Song& song;
			ParamAddress address;
		};
		std::vector<Lane> lanes{
		    {*synth.song, address_of(sound, params::Kind::Patched, params::LOCAL_LPF_FREQ, synth.clip->id())},
		    {*synth.song, address_of(sound, params::Kind::UnpatchedSound, params::UNPATCHED_BASS, synth.clip->id())},
		    {*kit.song, address_of(OwnerId::drum(*drum->id()), params::Kind::Patched, params::LOCAL_LPF_FREQ,
		                           kit.clip->id())},
		    {*kit.song, address_of(OwnerId::instrument(*kit.instrument->id()), params::Kind::UnpatchedGlobal,
		                           params::UNPATCHED_LPF_FREQ, kit.clip->id())},
		    {*synth.song,
		     address_of(OwnerId::song(), params::Kind::UnpatchedGlobal, params::UNPATCHED_LPF_FREQ, std::nullopt)},
		};
		const std::optional<ParamAddress> cable = made_cable(synth, PatchSource::LfoGlobal1, params::LOCAL_PITCH_ADJUST);
		expect(cable.has_value()).to_be_true();
		if (cable) {
			lanes.push_back({*synth.song, *cable});
		}
		if (cc) {
			lanes.push_back({*midi.song, *cc});
		}
		for (const Lane& lane : lanes) {
			expect(automate_and_position(lane.song, lane.address)).to_be_true();
			expect(clear(lane.song, lane.address)).to_equal(Error::NONE);
			expect(shows_as_base(lane.song, lane.address, kClip)).to_be_true();
		}
	});

	it("reveals each lane's clip value when a clip's or the song's automation is cleared all at once", _ {
		spec::SongFixture synth = spec::make_synth_song();
		const OwnerId sound = OwnerId::instrument(*synth.instrument->id());
		const std::optional<ParamAddress> cable = made_cable(synth, PatchSource::LfoGlobal1, params::LOCAL_PITCH_ADJUST);
		expect(cable.has_value()).to_be_true();
		std::vector<ParamAddress> clip_lanes{
		    address_of(sound, params::Kind::Patched, params::LOCAL_LPF_FREQ, synth.clip->id()),
		    address_of(sound, params::Kind::UnpatchedSound, params::UNPATCHED_BASS, synth.clip->id()),
		};
		if (cable) {
			clip_lanes.push_back(*cable);
		}
		for (const ParamAddress& address : clip_lanes) {
			expect(automate_and_position(*synth.song, address)).to_be_true();
		}
		const ParamAddress song_lpf =
		    address_of(OwnerId::song(), params::Kind::UnpatchedGlobal, params::UNPATCHED_LPF_FREQ, std::nullopt);
		expect(automate_and_position(*synth.song, song_lpf)).to_be_true();

		deluge::edits::Context ctx{*synth.song, synth.song->project};
		deluge::edits::ClearClip clear_clip{{synth.clip->id()}, /*clearAutomation=*/true, /*clearSequenceAndMPE=*/false};
		expect(deluge::edits::apply(ctx, clear_clip, static_cast<Action*>(nullptr))).to_equal(Error::NONE);
		for (const ParamAddress& address : clip_lanes) {
			expect(shows_as_base(*synth.song, address, kClip)).to_be_true();
		}
		deluge::edits::ClearSongAutomation clear_song;
		expect(deluge::edits::apply(ctx, clear_song, static_cast<Action*>(nullptr))).to_equal(Error::NONE);
		expect(shows_as_base(*synth.song, song_lpf, kClip)).to_be_true();
	});

	it("undoes a clear back to the automation and redoes it to the clip value", _ {
		spec::SongFixture synth = spec::make_synth_song();
		const ParamAddress lpf = address_of(OwnerId::instrument(*synth.instrument->id()), params::Kind::Patched,
		                                    params::LOCAL_LPF_FREQ, synth.clip->id());
		expect(automate_and_position(*synth.song, lpf)).to_be_true();
		deluge::app::change_root(deluge::ui::scenes::root_kind::kSession); // an undo step opens only with a view as the current UI
		actionLogger.deleteAllLogs();
		expect(clear(*synth.song, lpf)).to_equal(Error::NONE);
		expect(shows_as_base(*synth.song, lpf, kClip)).to_be_true();
		expect(actionLogger.revert(BEFORE, false, false)).to_be_true();
		const deluge::project::DocAutoParam* record = model_lane(*synth.song, lpf);
		expect(record).not_().to_be_null();
		if (record != nullptr) {
			expect(record->nodes().empty()).to_be_false();
			expect(base_value(0, *record)).to_equal(kClip);
		}
		expect(engine_value(*synth.song, lpf)).to_equal(std::optional{kEarly});
		expect(actionLogger.revert(AFTER, false, false)).to_be_true();
		expect(shows_as_base(*synth.song, lpf, kClip)).to_be_true();
		actionLogger.deleteAllLogs();
		deluge::app::take_down_uis();
	});

	it("finds a cable's depth on a synth and on a kit row", _ {
		spec::SongFixture synth = spec::make_synth_song();
		auto* sound = static_cast<SoundInstrument*>(synth.instrument);
		alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
		ModelStackWithAutoParam* cable =
		    legacy_cable(*synth.song, synth.clip, sound, &synth.clip->paramManager, 0, nullptr, PatchSource::LfoGlobal1,
		                 params::LOCAL_PITCH_ADJUST, true, memory);
		expect(cable).not_().to_be_null();
		if (cable != nullptr) {
			expect(cable->autoParam).not_().to_be_null();
		}
		expect(finds_again(*synth.song, *cable)).to_be_true();

		spec::SongFixture kit = spec::make_kit_song();
		auto* drum = spec::add_drum<SoundDrum>(kit);
		int32_t row_index = 0;
		NoteRow* row = kit.clip->getNoteRowForDrum(drum, &row_index);
		ModelStackWithAutoParam* drum_cable = legacy_cable(*kit.song, kit.clip, drum, &row->paramManager, row_index, row,
		                                                   PatchSource::Envelope0, params::LOCAL_LPF_FREQ, true, memory);
		expect(drum_cable).not_().to_be_null();
		if (drum_cable != nullptr) {
			expect(drum_cable->autoParam).not_().to_be_null();
		}
		expect(finds_again(*kit.song, *drum_cable)).to_be_true();
	});

	it("finds a MIDI clip's CC lane and its pitch bend", _ {
		spec::SongFixture f = spec::make_midi_song();
		auto* midi = static_cast<MIDIInstrument*>(f.instrument);
		for (const int32_t cc : {74, static_cast<int32_t>(CC_NUMBER_PITCH_BEND)}) {
			const std::optional<deluge::bridge::LaneTarget> lane =
			    midi->learnedLaneFor(*f.song, {.owner = OwnerId::clip(f.clip->id())}, cc, true);
			expect(lane.has_value()).to_be_true();
			if (lane) {
				expect(lane->auto_param).not_().to_be_null();
				expect(finds_again(*f.song, *lane)).to_be_true();
			}
		}
	});

	it("does not create a cable it cannot find", _ {
		spec::SongFixture f = spec::make_synth_song();
		PatchCableSet* set = f.clip->paramManager.getPatchCableSet();
		const uint8_t cables = set->numPatchCables;
		const ParamAddress absent = cable_address(OwnerId::instrument(*f.instrument->id()), PatchSource::LfoGlobal2,
		                                          params::LOCAL_OSC_A_VOLUME, f.clip->id());
		alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
		expect(deluge::test::param_stack_at(*f.song, absent, memory)).to_be_null();
		expect(set->numPatchCables).to_equal(cables);
	});

	it("creates a cable with the polarity asked", _ {
		spec::SongFixture f = spec::make_synth_song();
		const PatchSource source = PatchSource::Envelope1;
		const Polarity asked =
		    PatchCable::getDefaultPolarity(source) == Polarity::Bipolar ? Polarity::Unipolar : Polarity::Bipolar;
		const ParamAddress address =
		    cable_address(OwnerId::instrument(*f.instrument->id()), source, params::LOCAL_LPF_RESONANCE, f.clip->id());
		alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
		ModelStackWithAutoParam* made = deluge::test::cable_stack_at(*f.song, address, asked, memory);
		expect(made).not_().to_be_null();
		if (made != nullptr) {
			expect(made->autoParam).not_().to_be_null();
		}
		PatchCableSet* set = f.clip->paramManager.getPatchCableSet();
		deluge::instruments::classic::patch::CableTarget descriptor = deluge::instruments::classic::patch::CableTarget::param(params::LOCAL_LPF_RESONANCE);
		const uint8_t index = set->getPatchCableIndex(source, descriptor);
		expect(index).not_().to_equal(255);
		expect(set->patchCables[index].polarity).to_equal(asked);
		AutoParam* first = made->autoParam;
		alignas(ModelStackWithAutoParam) char again_memory[MODEL_STACK_MAX_SIZE];
		ModelStackWithAutoParam* again = deluge::test::cable_stack_at(*f.song, address, asked, again_memory);
		expect(again).not_().to_be_null();
		if (again != nullptr) {
			expect(again->autoParam).to_equal(first);
		}
	});

	it("refuses a cable on a full set", _ {
		spec::SongFixture f = spec::make_synth_song();
		PatchCableSet* set = f.clip->paramManager.getPatchCableSet();
		const OwnerId owner = OwnerId::instrument(*f.instrument->id());
		// Fill the set with distinct cables, from a few sources to the patched params.
		for (const PatchSource source : {PatchSource::Random, PatchSource::Velocity, PatchSource::Note}) {
			for (int32_t p = 0; set->numPatchCables < kMaxNumPatchCables && p < params::kNumParams; ++p) {
				alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
				(void)deluge::test::cable_stack_at(*f.song, cable_address(owner, source, p, f.clip->id()),
				                                   Polarity::Unipolar, memory);
			}
		}
		expect(set->numPatchCables).to_equal(static_cast<uint8_t>(kMaxNumPatchCables));
		alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
		const ParamAddress one_more =
		    cable_address(owner, PatchSource::Aftertouch, params::LOCAL_LPF_FREQ, f.clip->id());
		expect(deluge::test::cable_stack_at(*f.song, one_more, Polarity::Unipolar, memory)).to_be_null();
		expect(set->numPatchCables).to_equal(static_cast<uint8_t>(kMaxNumPatchCables));
	});

	it("refuses an address that names nothing", _ {
		spec::SongFixture f = spec::make_synth_song();
		const ParamAddress nowhere =
		    address_of(OwnerId::instrument(*f.instrument->id() + 1000), params::Kind::Patched, params::LOCAL_LPF_FREQ,
		               f.clip->id());
		expect(set(*f.song, nowhere, 0x10000000)).to_equal(Error::UNSPECIFIED);
	});
});

CPPSPEC_SPEC(param_by_address)
