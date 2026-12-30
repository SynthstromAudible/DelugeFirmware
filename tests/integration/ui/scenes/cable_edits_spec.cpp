// A patch cable's strength and polarity are set by its address: a strength write makes a missing cable with the
// polarity asked (in the engine and the record) and is one undo step; a polarity change writes the cable and the
// record and is not an undo step, as legacy's polarity switch is not; a full cable set refuses a new cable; and the
// reverb recomputes after a write to the cable it copies, the sidechain's to its send.

#include "app/hosts.h"
#include "definitions_cxx.hpp"
#include "model/action/action.h"
#include "model/action/action_logger.h"
#include "model/baselines.h"
#include "model/clip/instrument_clip.h"
#include "model/consequence/consequence.h"
#include "model/consequence/consequence_edit.h"
#include "model/edits/cable_model.h"
#include "model/edits/edit.h"
#include "model/edits/edit_cable.h"
#include "model/edits/param_address_for.h"
#include "model/edits/reversible_edit.h"
#include "model/edits/set_cable_polarity.h"
#include "model/edits/set_param_value.h"
#include "model/edits/set_patch_cable.h"
#include "model/edits/write_recorder.h"
#include "model/model_stack.h"
#include "model/project_bridge/param_stack.h"
#include "model/project_bridge/param_tree.h"
#include "model/project_bridge/patch_cable_words.h"
#include "model/song/song.h"
#include "modulation/action/action_type.h"
#include "modulation/automation/auto_param.h"
#include "modulation/automation/record_events.h"
#include "modulation/params/lane_publication.h"
#include "modulation/params/lane_snapshot.h"
#include "modulation/params/param.h"
#include "modulation/params/param_manager.h"
#include "modulation/params/structure_follow.h"
#include "modulation/patch/patch_cable.h"
#include "modulation/patch/patch_cable_set.h"
#include "playback/playback_handler.h"
#include "playback/recording_pass.h"
#include "plugin/types/param.h"
#include "ports/sound_facts.h"
#include "processing/engines/audio_engine.h"
#include "processing/players/playing_value.h"
#include "processing/sound/sound_drum.h"
#include "processing/sound/sound_instrument.h"
#include "project/baselines.h"
#include "project/lane_write_scope.h"
#include "project/param_address.h"
#include "project/param_automation.h"
#include "storage/document_format.h"
#include "support/cable_invariant.h"
#include "support/param_values.h"

#include "support/song_fixture.h"
#include "support/song_load.h"

#include "definitions_cxx.hpp"
#include "plugin/types/param.h"
#include "project/capture_stores.h"
#include "project/param_automation.h"
#include "project/param_layers.h"
#include "project/record_store.h"
#include "project/while_recording.h"
#include "ui/scenes/bind/ports/sound_facts.h"
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "ui/scenes/root_kinds.h"

#include "cppspec.hpp"

import deluge.instruments.classic.patch;

using namespace deluge::ui::scenes;
using deluge::project::OwnerId;
using deluge::project::ParamAddress;
namespace params = deluge::modulation::params;

namespace {

deluge::instruments::classic::patch::CableTarget just(int32_t param) {
	return deluge::instruments::classic::patch::CableTarget::param(static_cast<uint8_t>(param));
}

/// The address of @p f's synth's cable from @p source to @p destination.
ParamAddress cable(const spec::SongFixture& f, PatchSource source, int32_t destination) {
	return {.owner = OwnerId::instrument(*f.instrument->id()),
	        .space = deluge::project::ParamSpace::ENGINE,
	        .id = deluge::bridge::cable_depth(source, just(destination)),
	        .clip_id = f.clip->id()};
}

PatchCableSet& cables_of(const spec::SongFixture& f) {
	return *f.clip->paramManager.getPatchCableSet();
}

/// The engine's cable from @p source to @p destination on @p f's synth, or null.
PatchCable* engine_cable(const spec::SongFixture& f, PatchSource source, int32_t destination) {
	PatchCableSet& set = cables_of(f);
	const uint8_t index = set.getPatchCableIndex(source, just(destination));
	return index == 255 ? nullptr : &set.patchCables[index];
}

/// What the clip's cable records hold for the cable from @p source to @p destination: its polarity, and its depth's
/// lane value.
struct Recorded {
	Polarity polarity;
	int32_t amount;
};

/// The records' cable from @p source to @p destination on @p f's synth, or nullopt.
std::optional<Recorded> recorded(const spec::SongFixture& f, PatchSource source, int32_t destination) {
	PatchCableSet& set = cables_of(f);
	const std::optional<size_t> index = set.records().find(source, just(destination));
	if (!index) {
		return std::nullopt;
	}
	const deluge::plugin::ParamId depth = deluge::bridge::cable_depth(source, just(destination));
	int32_t amount = 0;
	for (const deluge::project::DocCableDepth& entry : set.depthStore()) {
		if (entry.depth == depth) {
			amount = base_value(0, entry.amount);
		}
	}
	return Recorded{static_cast<Polarity>(set.records()[*index].polarity), amount};
}

Error apply(const spec::SongFixture& f, deluge::edits::Edit& edit) {
	deluge::edits::Context ctx{*f.song, f.song->project};
	return deluge::edits::apply(ctx, edit);
}

/// @p f's synth, as an owner address (its clip's params).
ParamAddress owner_of(const spec::SongFixture& f) {
	return {.owner = OwnerId::instrument(*f.instrument->id()), .clip_id = f.clip->id()};
}

const deluge::instruments::classic::patch::CableRecord kCutoff{
    PatchSource::Random, just(params::LOCAL_LPF_FREQ), deluge::instruments::classic::patch::CablePolarity::Bipolar};

/// The compiled cables of @p set (the player's), as depth ids.
std::vector<uint32_t> compiled(const PatchCableSet& set) {
	std::vector<uint32_t> ids;
	for (const deluge::instruments::classic::patch::CableRecord& record : set.records().records()) {
		ids.push_back(deluge::bridge::cable_depth(record.source, record.target).value);
	}
	return ids;
}

/// The cables of @p set's model list, as depth ids.
std::vector<uint32_t> listed(const PatchCableSet& set) {
	std::vector<uint32_t> ids;
	for (const deluge::instruments::classic::patch::CableRecord& record :
	     deluge::edits::cables::records_of(set.cableList()).records()) {
		ids.push_back(deluge::bridge::cable_depth(record.source, record.target).value);
	}
	return ids;
}

/// Give @p f's synth the route from @p source to @p destination at @p amount (and @p polarity) as its baseline, and
/// follow it as the publish point does.
void set_route(spec::SongFixture& f, PatchSource source, int32_t destination, int32_t amount, Polarity polarity) {
	const OwnerId owner = OwnerId::instrument(*f.instrument->id());
	{
		const deluge::project::LaneWriteScope seed{deluge::project::LaneWrite::Fresh}; // the spec's seed
		(*f.song->project.baselines.by_owner.write(
		     owner, deluge::edits::sink<deluge::project::BaselineRecords>(f.song->project)))
		    .routes[deluge::bridge::cable_depth(source, just(destination))] =
		    deluge::project::RouteBaseline{.amount = amount, .polarity = static_cast<uint8_t>(polarity)};
	}
	deluge::model::follow_baselines(*f.song, owner);
	deluge::modulation::followPendingStructure(*f.song).finish();
}

/// The clip offset of @p f's clip's model lane of the cable from @p source to @p destination, or nullopt.
std::optional<int64_t> model_offset(const spec::SongFixture& f, PatchSource source, int32_t destination) {
	const deluge::project::DocParamManager* set =
	    f.song->project.backed_params.find(OwnerId::instrument(*f.instrument->id()), f.clip->id());
	if (set == nullptr) {
		return std::nullopt;
	}
	const deluge::plugin::ParamId depth = deluge::bridge::cable_depth(source, just(destination));
	for (const deluge::project::DocCableDepth& lane : set->cable_depths) {
		if (lane.depth == depth) {
			return lane.amount.clip_offset;
		}
	}
	return std::nullopt;
}

/// The strength the render is handed for @p set's cable from @p source to @p destination once @p song is handed to it,
/// as a load hands it: its published offset over its published baseline.
std::optional<int64_t> published_strength(Song& song, PatchCableSet& set, PatchSource source, int32_t destination) {
	(void)deluge::modulation::publishSongLanes(song);
	const deluge::modulation::LaneSnapshot* published = set.published();
	if (published == nullptr) {
		return std::nullopt;
	}
	const int32_t key = PatchCableSet::getParamId(just(destination), source);
	const std::optional<int64_t> offset = published->clip_offset(key);
	return offset ? std::optional{*offset + published->frame(key).baseline} : std::nullopt;
}

Polarity other_than(Polarity polarity) {
	return polarity == Polarity::Bipolar ? Polarity::Unipolar : Polarity::Bipolar;
}

/// @return How many of @p step's records hold an Edit's own way back rather than record pairs (as a structure delta
///         did): none, where the step holds what it changed as versions.
std::size_t inverses_in(const Action* step) {
	std::size_t count = 0;
	for (const Consequence* c = step != nullptr ? step->firstConsequence : nullptr; c != nullptr; c = c->next) {
		const deluge::edits::ReversibleEdit* inverse =
		    c->type == Consequence::CONSEQUENCE_EDIT ? static_cast<const ConsequenceEdit*>(c)->inverse() : nullptr;
		count += inverse == nullptr || inverse->merge_key() != deluge::edits::MergeKey::RECORD_PAIRS ? 1 : 0;
	}
	return count;
}

/// @p ids in order.
std::vector<uint32_t> sorted(std::vector<uint32_t> ids) {
	std::ranges::sort(ids);
	return ids;
}

/// The depth id of @p f's synth's cable from @p source to @p destination.
uint32_t depth_of(PatchSource source, int32_t destination) {
	return deluge::bridge::cable_depth(source, just(destination)).value;
}

/// Makes @p f's synth's cable from @p source to @p destination at @p amount, in no step.
void make_cable(const spec::SongFixture& f, PatchSource source, int32_t destination, int32_t amount) {
	deluge::edits::SetPatchCable made{cable(f, source, destination), amount, Polarity::Bipolar,
	                                  deluge::project::WhileRecording::Record};
	(void)apply(f, made);
	actionLogger.deleteAllLogs();
}

/// @return The clip offset and node count of @p f's synth's depth lane from @p source to @p destination; none where
///         the model holds no such lane.
std::optional<std::pair<int64_t, size_t>> lane_state(const spec::SongFixture& f, PatchSource source,
                                                     int32_t destination) {
	const deluge::project::DocAutoParam* lane = f.song->project.read_param(cable(f, source, destination));
	if (lane == nullptr) {
		return std::nullopt;
	}
	return std::pair{lane->clip_offset, lane->nodes().size()};
}

/// @brief A song recording on its internal clock, as a PLAY with RECORD armed leaves it; undone when the scope ends.
struct Recording {
	Recording() {
		playbackHandler.playbackState = PLAYBACK_SWITCHED_ON | PLAYBACK_CLOCK_INTERNAL_ACTIVE;
		playbackHandler.recording = RecordingMode::NORMAL;
	}
	Recording(const Recording&) = delete;
	Recording& operator=(const Recording&) = delete;
	~Recording() {
		playbackHandler.recording = RecordingMode::OFF;
		playbackHandler.playbackState = 0;
	}
};

} // namespace

// clang-format off
describe cable_edits("a patch cable set by its address", ${
	it("creates a missing cable with the polarity asked, then sets its strength", _ {
		spec::SongFixture f = spec::make_synth_song();
		const PatchSource source = PatchSource::Envelope1;
		const Polarity asked = other_than(PatchCable::getDefaultPolarity(source));
		const ParamAddress address = cable(f, source, params::LOCAL_LPF_RESONANCE);
		deluge::edits::SetPatchCable edit{address, 0x12345678, asked, deluge::project::WhileRecording::Record};
		expect(apply(f, edit)).to_equal(Error::NONE);
		PatchCable* made = engine_cable(f, source, params::LOCAL_LPF_RESONANCE);
		expect(made).not_().to_be_null();
		if (made != nullptr) {
			expect(made->polarity).to_equal(asked);
			expect(cableValueForTest(cables_of(f), *made)).to_equal(0x12345678);
		}
		const std::optional<Recorded> entry = recorded(f, source, params::LOCAL_LPF_RESONANCE);
		expect(entry.has_value()).to_be_true();
		if (entry) {
			expect(entry->polarity).to_equal(asked);
			expect(entry->amount).to_equal(0x12345678);
		}
	});

	it("sets an existing cable's strength without touching its polarity", _ {
		spec::SongFixture f = spec::make_synth_song();
		const ParamAddress address = cable(f, PatchSource::LfoGlobal1, params::LOCAL_PITCH_ADJUST);
		deluge::edits::SetPatchCable first{address, 0x01000000, Polarity::Bipolar, deluge::project::WhileRecording::Record};
		expect(apply(f, first)).to_equal(Error::NONE);
		deluge::edits::SetPatchCable second{address, 0x02000000, Polarity::Unipolar, deluge::project::WhileRecording::Record};
		expect(apply(f, second)).to_equal(Error::NONE);
		PatchCable* existing = engine_cable(f, PatchSource::LfoGlobal1, params::LOCAL_PITCH_ADJUST);
		expect(existing).not_().to_be_null();
		if (existing != nullptr) {
			expect(existing->polarity).to_equal(Polarity::Bipolar);
			expect(cableValueForTest(cables_of(f), *existing)).to_equal(0x02000000);
		}
	});

	it("refuses a cable on a full set, leaving the set as it was", _ {
		spec::SongFixture f = spec::make_synth_song();
		for (const PatchSource source : {PatchSource::Random, PatchSource::Velocity, PatchSource::Note}) {
			for (int32_t p = 0; cables_of(f).numPatchCables < kMaxNumPatchCables && p < params::kNumParams; ++p) {
				deluge::edits::SetPatchCable fill{cable(f, source, p), 0, Polarity::Unipolar, deluge::project::WhileRecording::Record};
				(void)apply(f, fill);
			}
		}
		expect(cables_of(f).numPatchCables).to_equal(static_cast<uint8_t>(kMaxNumPatchCables));
		deluge::edits::SetPatchCable one_more{cable(f, PatchSource::Aftertouch, params::LOCAL_LPF_FREQ), 0x01000000,
		                                      Polarity::Unipolar, deluge::project::WhileRecording::Record};
		expect(apply(f, one_more)).to_equal(Error::TooManyPatchCables); // #5425 names the refusal
		expect(cables_of(f).numPatchCables).to_equal(static_cast<uint8_t>(kMaxNumPatchCables));
		expect(engine_cable(f, PatchSource::Aftertouch, params::LOCAL_LPF_FREQ)).to_be_null();
	});

	it("is one undo step for a strength write, which restores the strength", _ {
		spec::SongFixture f = spec::make_synth_song();
		const ParamAddress address = cable(f, PatchSource::LfoGlobal1, params::LOCAL_PITCH_ADJUST);
		deluge::edits::SetPatchCable made{address, 0x01000000, Polarity::Bipolar, deluge::project::WhileRecording::Record};
		expect(apply(f, made)).to_equal(Error::NONE);
		deluge::app::change_root(deluge::ui::scenes::root_kind::kSession); // an undo step opens only with a view as the current UI
		actionLogger.deleteAllLogs();
		deluge::edits::SetPatchCable turned{address, 0x03000000, Polarity::Bipolar, deluge::project::WhileRecording::Record};
		expect(apply(f, turned)).to_equal(Error::NONE);
		Action* action = actionLogger.firstAction[BEFORE];
		expect(action).not_().to_be_null();
		if (action != nullptr) {
			expect(action->nextAction).to_be_null();
		}
		expect(actionLogger.revert(BEFORE, false, false)).to_be_true();
		expect(cableValueForTest(cables_of(f), *engine_cable(f, PatchSource::LfoGlobal1, params::LOCAL_PITCH_ADJUST)))
		    .to_equal(0x01000000);
		actionLogger.deleteAllLogs();
		deluge::app::take_down_uis();
	});

	it("flips an existing cable's polarity in the engine and the record, as an undo step", _ {
		spec::SongFixture f = spec::make_synth_song();
		const ParamAddress address = cable(f, PatchSource::LfoGlobal1, params::LOCAL_PITCH_ADJUST);
		deluge::edits::SetPatchCable made{address, 0x01000000, Polarity::Bipolar, deluge::project::WhileRecording::Record};
		expect(apply(f, made)).to_equal(Error::NONE);
		deluge::app::change_root(deluge::ui::scenes::root_kind::kSession);
		actionLogger.deleteAllLogs();
		deluge::edits::SetCablePolarity flip{address, Polarity::Unipolar};
		expect(apply(f, flip)).to_equal(Error::NONE);
		expect(actionLogger.firstAction[BEFORE]).not_().to_be_null();
		expect(engine_cable(f, PatchSource::LfoGlobal1, params::LOCAL_PITCH_ADJUST)->polarity)
		    .to_equal(Polarity::Unipolar);
		const std::optional<Recorded> entry = recorded(f, PatchSource::LfoGlobal1, params::LOCAL_PITCH_ADJUST);
		expect(entry.has_value()).to_be_true();
		if (entry) {
			expect(entry->polarity).to_equal(Polarity::Unipolar);
		}
		deluge::app::take_down_uis();
	});

	it("writes a flip to the record for a cable the record has not taken yet", _ {
		spec::SongFixture f = spec::make_synth_song();
		// A cable made in the engine alone, as the gold knob's own resolution makes one.
		alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
		ModelStackWithThreeMainThings* stack = setupModelStackWithThreeMainThingsIncludingNoteRow(
		    memory, f.song, f.clip, 0, nullptr, static_cast<SoundInstrument*>(f.instrument), &f.clip->paramManager);
		ParamCollectionSummary* summary = f.clip->paramManager.getPatchCableSetSummary();
		ModelStackWithParamId* with_id = stack->addParamCollectionSummary(summary)->addParamId(
		    PatchCableSet::getParamId(just(params::LOCAL_PITCH_ADJUST), PatchSource::LfoGlobal1));
		expect(summary->paramCollection->getAutoParamFromId(with_id, true)->autoParam).not_().to_be_null();
		const ParamAddress address = cable(f, PatchSource::LfoGlobal1, params::LOCAL_PITCH_ADJUST);
		const Polarity flipped =
		    other_than(engine_cable(f, PatchSource::LfoGlobal1, params::LOCAL_PITCH_ADJUST)->polarity);
		deluge::edits::SetCablePolarity flip{address, flipped};
		expect(apply(f, flip)).to_equal(Error::NONE);
		const std::optional<Recorded> entry = recorded(f, PatchSource::LfoGlobal1, params::LOCAL_PITCH_ADJUST);
		expect(entry.has_value()).to_be_true();
		if (entry) {
			expect(entry->polarity).to_equal(flipped);
		}
	});

	it("refuses a polarity change on a cable that does not exist", _ {
		spec::SongFixture f = spec::make_synth_song();
		deluge::edits::SetCablePolarity flip{cable(f, PatchSource::LfoGlobal2, params::LOCAL_OSC_A_VOLUME),
		                                     Polarity::Unipolar};
		expect(apply(f, flip)).to_equal(Error::UNSPECIFIED);
		expect(engine_cable(f, PatchSource::LfoGlobal2, params::LOCAL_OSC_A_VOLUME)).to_be_null();
	});

	it("raises the reverb's recompute after a write to the sidechain-to-reverb cable", _ {
		spec::SongFixture f = spec::make_synth_song();
		AudioEngine::mustUpdateReverbParamsBeforeNextRender = false;
		deluge::edits::SetPatchCable send{cable(f, PatchSource::Sidechain, params::GLOBAL_VOLUME_POST_REVERB_SEND),
		                                  0x01000000, Polarity::Unipolar, deluge::project::WhileRecording::Record};
		expect(apply(f, send)).to_equal(Error::NONE);
		expect(AudioEngine::mustUpdateReverbParamsBeforeNextRender.load()).to_be_true();
		AudioEngine::mustUpdateReverbParamsBeforeNextRender = false;
	});
	it("follows two edits with no publish between at the one publish, with one compile", _ {
		spec::SongFixture f = spec::make_synth_song();
		PatchCableSet& set = cables_of(f);
		deluge::modulation::publishDirtyLanes(true);
		const std::vector<uint32_t> before = compiled(set);
		expect(deluge::edits::cables::add(*f.song, owner_of(f), kCutoff).has_value()).to_be_true();
		const std::optional<size_t> at =
		    deluge::edits::cables::index_in(set.cableList(), kCutoff.source, kCutoff.target);
		expect(at.has_value()).to_be_true();
		expect(deluge::edits::cables::set_polarity(*f.song, owner_of(f), at.value_or(0),
		                                           deluge::instruments::classic::patch::CablePolarity::Unipolar)
		           .has_value())
		    .to_be_true();
		expect(compiled(set)).to_equal(before); // the player waits for the publish
		const uint32_t compiles = PatchCableSet::patchingCompiles();
		deluge::modulation::publishDirtyLanes(true);
		expect(PatchCableSet::patchingCompiles() - compiles).to_equal(1u);
		const std::optional<size_t> played = set.records().find(kCutoff.source, kCutoff.target);
		expect(played.has_value()).to_be_true();
		if (played) {
			expect(set.records()[*played].polarity).to_equal(deluge::instruments::classic::patch::CablePolarity::Unipolar);
		}
		expect(deluge::test::cables_follow_list(set)).to_be_true();
		std::vector<uint32_t> model = listed(set);
		std::vector<uint32_t> player = compiled(set);
		std::ranges::sort(model);
		std::ranges::sort(player);
		expect(player).to_equal(model);
	});

	it("writes a new cable's depth before the publish, and one undo takes back the cable and the write", _ {
		spec::SongFixture f = spec::make_synth_song();
		PatchCableSet& set = cables_of(f);
		deluge::app::change_root(deluge::ui::scenes::root_kind::kSession); // an undo step opens only with a view as the current UI
		actionLogger.deleteAllLogs();
		const std::optional<deluge::bridge::LaneTarget> lane =
		    deluge::edits::cableDepthLaneForEdit(*f.song, owner_of(f), kCutoff.source, kCutoff.target);
		expect(lane.has_value()).to_be_true();
		const std::optional<ParamAddress> address = lane ? deluge::edits::addressFor(*lane) : std::nullopt;
		expect(address.has_value()).to_be_true();
		if (address) {
			deluge::edits::SetParamValue write{*address, 1 << 28, deluge::project::WhileRecording::Record, 0, 0, deluge::edits::SetParamValue::Resolve::EXACT};
			expect(apply(f, write)).to_equal(Error::NONE);
			expect(deluge::players::shownValue(set, PatchCableSet::getParamId(kCutoff.target, kCutoff.source)))
			    .to_equal(1 << 28);
			expect(actionLogger.revert(BEFORE, false, false)).to_be_true();
			expect(deluge::edits::cables::index_in(set.cableList(), kCutoff.source, kCutoff.target).has_value())
			    .to_be_false();
			expect(set.getPatchCableIndex(kCutoff.source, kCutoff.target)).to_equal(uint8_t{255});
		}
		actionLogger.deleteAllLogs();
		deluge::app::take_down_uis();
	});

	it("finds a cable added by address for a depth write in the same job, before the publish", _ {
		spec::SongFixture f = spec::make_synth_song();
		PatchCableSet& set = cables_of(f);
		deluge::app::change_root(deluge::ui::scenes::root_kind::kSession);
		actionLogger.deleteAllLogs();
		expect(deluge::edits::cables::add(*f.song, owner_of(f), kCutoff).has_value()).to_be_true();
		const std::optional<deluge::bridge::LaneTarget> lane =
		    deluge::edits::cableDepthLaneForEdit(*f.song, owner_of(f), kCutoff.source, kCutoff.target);
		expect(lane.has_value()).to_be_true();
		const std::optional<ParamAddress> address = lane ? deluge::edits::addressFor(*lane) : std::nullopt;
		if (address) {
			deluge::edits::SetParamValue write{*address, 1 << 26, deluge::project::WhileRecording::Record, 0, 0, deluge::edits::SetParamValue::Resolve::EXACT};
			expect(apply(f, write)).to_equal(Error::NONE);
			expect(deluge::players::shownValue(set, PatchCableSet::getParamId(kCutoff.target, kCutoff.source)))
			    .to_equal(1 << 26);
		}
		expect(deluge::test::cables_follow_list(set)).to_be_true();
		actionLogger.deleteAllLogs();
		deluge::app::take_down_uis();
	});

	it("shows the automation view a cable added before the publish", _ {
		spec::SongFixture f = spec::make_synth_song();
		PatchCableSet& set = cables_of(f);
		expect(deluge::edits::cables::index_in(set.cableList(), kCutoff.source, kCutoff.target).has_value()).to_be_false();
		expect(deluge::edits::cables::add(*f.song, owner_of(f), kCutoff).has_value()).to_be_true();
		expect(set.getPatchCableIndex(kCutoff.source, kCutoff.target)).to_equal(uint8_t{255}); // not followed yet
		expect(deluge::edits::cables::index_in(set.cableList(), kCutoff.source, kCutoff.target).has_value()).to_be_true();
		deluge::modulation::publishDirtyLanes(true);
	});

	it("adds a cable to one kit row by its owner address, the other rows untouched", _ {
		spec::SongFixture f = spec::make_kit_song();
		auto* first = spec::add_drum<SoundDrum>(f);
		auto* second = spec::add_drum<SoundDrum>(f);
		deluge::bridge::bind_clip_to_tree(f.song->project, *f.clip);
		int32_t firstIndex = 0;
		int32_t secondIndex = 0;
		NoteRow* firstRow = f.clip->getNoteRowForDrum(first, &firstIndex);
		NoteRow* secondRow = f.clip->getNoteRowForDrum(second, &secondIndex);
		expect(firstRow).not_().to_be_null();
		expect(secondRow).not_().to_be_null();
		if (firstRow == nullptr || secondRow == nullptr) {
			return;
		}
		PatchCableSet& firstSet = *firstRow->paramManager.getPatchCableSet();
		PatchCableSet& secondSet = *secondRow->paramManager.getPatchCableSet();
		const size_t firstBefore = firstSet.cableList().size();
		const std::vector<uint32_t> secondBefore = compiled(secondSet);
		alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
		ModelStackWithThreeMainThings* stack =
		    setupModelStackWithTimelineCounter(memory, f.song, f.clip)->addNoteRowAndExtraStuff(firstIndex, firstRow);
		const std::optional<ParamAddress> owner = deluge::edits::ownerAddressFor(*stack);
		expect(owner.has_value()).to_be_true();
		if (!owner) {
			return;
		}
		deluge::edits::EditCable add = deluge::edits::EditCable::add(*owner, kCutoff);
		expect(apply(f, add)).to_equal(Error::NONE);
		expect(firstSet.cableList().size()).to_equal(firstBefore + 1);
		expect(firstSet.getPatchCableIndex(kCutoff.source, kCutoff.target)).not_().to_equal(uint8_t{255});
		expect(compiled(secondSet)).to_equal(secondBefore);
		actionLogger.deleteAllLogs();
	});

	it("refuses a cable edit on a MIDI clip's owner and on an audio clip's, recording nothing", _ {
		{
			spec::SongFixture f = spec::make_midi_song();
			actionLogger.deleteAllLogs();
			deluge::edits::EditCable add = deluge::edits::EditCable::add(owner_of(f), kCutoff);
			expect(apply(f, add)).to_equal(Error::UNSPECIFIED);
			expect(actionLogger.firstAction[BEFORE]).to_be_null();
		}
		{
			spec::AudioSongFixture f = spec::make_audio_clip_song();
			actionLogger.deleteAllLogs();
			deluge::edits::EditCable add = deluge::edits::EditCable::add({.owner = OwnerId::clip(f.clip->id())}, kCutoff);
			deluge::edits::Context ctx{*f.song, f.song->project};
			expect(deluge::edits::apply(ctx, add)).to_equal(Error::UNSPECIFIED);
			expect(actionLogger.firstAction[BEFORE]).to_be_null();
		}
	});

	it("plays its owner's route though the clip lacks it, with the route's polarity", _ {
		spec::SongFixture f = spec::make_synth_song();
		set_route(f, PatchSource::Envelope1, params::LOCAL_LPF_RESONANCE, 0x20000000, Polarity::Unipolar);
		const uint32_t depth = deluge::bridge::cable_depth(PatchSource::Envelope1, just(params::LOCAL_LPF_RESONANCE)).value;
		expect(compiled(cables_of(f))).to_contain(depth);
		expect(listed(cables_of(f))).not_().to_contain(depth);
		PatchCable* derived = engine_cable(f, PatchSource::Envelope1, params::LOCAL_LPF_RESONANCE);
		expect(derived).not_().to_be_null();
		if (derived != nullptr) {
			expect(derived->polarity).to_equal(Polarity::Unipolar);
			expect(cableValueForTest(cables_of(f), *derived)).to_equal(0x20000000);
		}
		expect(model_offset(f, PatchSource::Envelope1, params::LOCAL_LPF_RESONANCE)).to_equal(std::optional<int64_t>{});
	});

	it("lists its owner's route in the menu though the clip lacks it, with the route's polarity", _ {
		spec::SongFixture f = spec::make_synth_song();
		set_route(f, PatchSource::Envelope1, params::LOCAL_LPF_RESONANCE, 0x20000000, Polarity::Unipolar);
		const uint32_t depth = deluge::bridge::cable_depth(PatchSource::Envelope1, just(params::LOCAL_LPF_RESONANCE)).value;
		std::vector<std::pair<uint32_t, Polarity>> menu;
		for (const auto& listed_cable : deluge::ports::sound_facts().cables(owner_of(f))) {
			menu.emplace_back(listed_cable.depth.value, listed_cable.polarity);
		}
		expect(menu).to_contain(std::pair{depth, Polarity::Unipolar});
	});

	it("stops playing its owner's route when the route goes to 0", _ {
		spec::SongFixture f = spec::make_synth_song();
		set_route(f, PatchSource::Envelope1, params::LOCAL_LPF_RESONANCE, 0x20000000, Polarity::Unipolar);
		set_route(f, PatchSource::Envelope1, params::LOCAL_LPF_RESONANCE, 0, Polarity::Unipolar);
		expect(engine_cable(f, PatchSource::Envelope1, params::LOCAL_LPF_RESONANCE)).to_be_null();
	});

	it("saves no route the clip lacks, and plays it again after a load", _ {
		spec::SongFixture f = spec::make_synth_song();
		set_route(f, PatchSource::Envelope1, params::LOCAL_LPF_RESONANCE, 0x20000000, Polarity::Unipolar);
		const std::string json = spec::saved_json(*f.song);
		Song* again = spec::load_song(json, deluge::storage::DocumentFormat::JSON);
		expect(again).not_().to_be_null();
		if (again == nullptr) {
			return;
		}
		SoundInstrument* synth = spec::first_synth(*again);
		InstrumentClip* clip = synth != nullptr ? static_cast<InstrumentClip*>(synth->getActiveClip()) : nullptr;
		expect(clip).not_().to_be_null();
		if (clip == nullptr) {
			return;
		}
		PatchCableSet& set = *clip->paramManager.getPatchCableSet();
		const uint32_t depth = deluge::bridge::cable_depth(PatchSource::Envelope1, just(params::LOCAL_LPF_RESONANCE)).value;
		expect(compiled(set)).to_contain(depth);
		expect(listed(set)).not_().to_contain(depth);
		const uint8_t index = set.getPatchCableIndex(PatchSource::Envelope1, just(params::LOCAL_LPF_RESONANCE));
		expect(index).not_().to_equal(uint8_t{255});
		if (index != 255) {
			expect(set.patchCables[index].polarity).to_equal(Polarity::Unipolar);
			expect(cableValueForTest(set, set.patchCables[index])).to_equal(0x20000000);
		}
	});

	it("makes a route the clip lacks its own when its strength is edited, keeping the route's polarity", _ {
		spec::SongFixture f = spec::make_synth_song();
		set_route(f, PatchSource::Envelope1, params::LOCAL_LPF_RESONANCE, 0x20000000, Polarity::Unipolar);
		deluge::edits::SetPatchCable edit{cable(f, PatchSource::Envelope1, params::LOCAL_LPF_RESONANCE), 0x30000000,
		                                  Polarity::Bipolar, deluge::project::WhileRecording::Record};
		expect(apply(f, edit)).to_equal(Error::NONE);
		const uint32_t depth = deluge::bridge::cable_depth(PatchSource::Envelope1, just(params::LOCAL_LPF_RESONANCE)).value;
		expect(listed(cables_of(f))).to_contain(depth);
		expect(model_offset(f, PatchSource::Envelope1, params::LOCAL_LPF_RESONANCE)).to_equal(std::optional<int64_t>{0x10000000});
		PatchCable* own = engine_cable(f, PatchSource::Envelope1, params::LOCAL_LPF_RESONANCE);
		expect(own).not_().to_be_null();
		if (own != nullptr) {
			expect(own->polarity).to_equal(Polarity::Unipolar);
			expect(cableValueForTest(cables_of(f), *own)).to_equal(0x30000000);
		}
	});

	it("makes a route the clip lacks its own when a knob writes its strength, and saves what it wrote", _ {
		for (const auto resolve : {deluge::edits::SetParamValue::Resolve::WRITE, deluge::edits::SetParamValue::Resolve::LEARNED,
		                           deluge::edits::SetParamValue::Resolve::EXACT}) {
			spec::SongFixture f = spec::make_synth_song();
			set_route(f, PatchSource::Envelope1, params::LOCAL_LPF_RESONANCE, 0x20000000, Polarity::Unipolar);
			deluge::edits::SetParamValue turn{cable(f, PatchSource::Envelope1, params::LOCAL_LPF_RESONANCE), 0x30000000, deluge::project::WhileRecording::Record, 0, 0,
			                                  resolve};
			expect(apply(f, turn)).to_equal(Error::NONE);
			const uint32_t depth = deluge::bridge::cable_depth(PatchSource::Envelope1, just(params::LOCAL_LPF_RESONANCE)).value;
			expect(listed(cables_of(f))).to_contain(depth);
			expect(model_offset(f, PatchSource::Envelope1, params::LOCAL_LPF_RESONANCE))
			    .to_equal(std::optional<int64_t>{0x10000000});
			const std::string json = spec::saved_json(*f.song);
			Song* again = spec::load_song(json, deluge::storage::DocumentFormat::JSON);
			expect(again).not_().to_be_null();
			if (again == nullptr) {
				continue;
			}
			SoundInstrument* synth = spec::first_synth(*again);
			InstrumentClip* clip = synth != nullptr ? static_cast<InstrumentClip*>(synth->getActiveClip()) : nullptr;
			expect(clip).not_().to_be_null();
			if (clip == nullptr) {
				continue;
			}
			PatchCableSet& set = *clip->paramManager.getPatchCableSet();
			expect(listed(set)).to_contain(depth);
			const uint8_t index = set.getPatchCableIndex(PatchSource::Envelope1, just(params::LOCAL_LPF_RESONANCE));
			expect(index).not_().to_equal(uint8_t{255});
			expect(published_strength(*again, set, PatchSource::Envelope1, params::LOCAL_LPF_RESONANCE))
			    .to_equal(std::optional<int64_t>{0x30000000});
			actionLogger.deleteAllLogs();
		}
	});

	it("plays a route the clip made its own at the strength it was saved with, after a load", _ {
		spec::SongFixture f = spec::make_synth_song();
		set_route(f, PatchSource::Envelope1, params::LOCAL_LPF_RESONANCE, 0x20000000, Polarity::Unipolar);
		deluge::edits::SetPatchCable edit{cable(f, PatchSource::Envelope1, params::LOCAL_LPF_RESONANCE), 0x30000000,
		                                  Polarity::Bipolar, deluge::project::WhileRecording::Record};
		expect(apply(f, edit)).to_equal(Error::NONE);
		Song* again = spec::load_song(spec::saved_json(*f.song), deluge::storage::DocumentFormat::JSON);
		expect(again).not_().to_be_null();
		SoundInstrument* synth = again != nullptr ? spec::first_synth(*again) : nullptr;
		InstrumentClip* clip = synth != nullptr ? static_cast<InstrumentClip*>(synth->getActiveClip()) : nullptr;
		expect(clip).not_().to_be_null();
		if (clip == nullptr) {
			return;
		}
		expect(published_strength(*again, *clip->paramManager.getPatchCableSet(), PatchSource::Envelope1,
		                          params::LOCAL_LPF_RESONANCE))
		    .to_equal(std::optional<int64_t>{0x30000000});
	});

	it("keeps a full clip's own cables first, patching no route it has no slot for", _ {
		spec::SongFixture f = spec::make_synth_song();
		for (const PatchSource source : {PatchSource::Random, PatchSource::Velocity, PatchSource::Note}) {
			for (int32_t p = 0; cables_of(f).numPatchCables < kMaxNumPatchCables && p < params::kNumParams; ++p) {
				deluge::edits::SetPatchCable fill{cable(f, source, p), 0, Polarity::Unipolar, deluge::project::WhileRecording::Record};
				(void)apply(f, fill);
			}
		}
		const std::vector<uint32_t> own = listed(cables_of(f));
		set_route(f, PatchSource::Aftertouch, params::LOCAL_LPF_FREQ, 0x20000000, Polarity::Unipolar);
		expect(cables_of(f).numPatchCables).to_equal(static_cast<uint8_t>(kMaxNumPatchCables));
		expect(engine_cable(f, PatchSource::Aftertouch, params::LOCAL_LPF_FREQ)).to_be_null();
		expect(listed(cables_of(f))).to_equal(own);
	});
	it("joins a cable made with steps off to the open step, whose undo takes back both", _ {
		spec::SongFixture f = spec::make_synth_song();
		make_cable(f, PatchSource::LfoGlobal1, params::LOCAL_PITCH_ADJUST, 0x01000000);
		deluge::app::change_root(deluge::ui::scenes::root_kind::kSession);
		actionLogger.deleteAllLogs();
		deluge::edits::SetCablePolarity flip{cable(f, PatchSource::LfoGlobal1, params::LOCAL_PITCH_ADJUST), Polarity::Unipolar};
		expect(apply(f, flip)).to_equal(Error::NONE);
		actionLogger.set_steps_allowed(false);
		deluge::edits::EditCable add = deluge::edits::EditCable::add(owner_of(f), kCutoff);
		expect(apply(f, add)).to_equal(Error::NONE);
		actionLogger.set_steps_allowed(true);
		expect(listed(cables_of(f))).to_contain(depth_of(kCutoff.source, params::LOCAL_LPF_FREQ));
		expect(actionLogger.revert(BEFORE, false, false)).to_be_true();
		expect(listed(cables_of(f))).not_().to_contain(depth_of(kCutoff.source, params::LOCAL_LPF_FREQ));
		expect(engine_cable(f, PatchSource::LfoGlobal1, params::LOCAL_PITCH_ADJUST)->polarity).to_equal(Polarity::Bipolar);
		expect(recorded(f, PatchSource::LfoGlobal1, params::LOCAL_PITCH_ADJUST)->polarity).to_equal(Polarity::Bipolar);
		expect(actionLogger.firstAction[BEFORE]).to_be_null();
		actionLogger.deleteAllLogs();
		deluge::app::take_down_uis();
	});

	it("undoes and redoes a cable add, the list and its depth lane back exactly", _ {
		spec::SongFixture f = spec::make_synth_song();
		deluge::app::change_root(deluge::ui::scenes::root_kind::kSession);
		actionLogger.deleteAllLogs();
		deluge::edits::EditCable add = deluge::edits::EditCable::add(owner_of(f), kCutoff);
		expect(apply(f, add)).to_equal(Error::NONE);
		expect(inverses_in(actionLogger.firstAction[BEFORE])).to_equal(size_t{0});
		expect(model_offset(f, kCutoff.source, params::LOCAL_LPF_FREQ)).to_equal(std::optional<int64_t>{0});
		expect(actionLogger.revert(BEFORE, false, false)).to_be_true();
		expect(listed(cables_of(f))).not_().to_contain(depth_of(kCutoff.source, params::LOCAL_LPF_FREQ));
		expect(model_offset(f, kCutoff.source, params::LOCAL_LPF_FREQ)).to_equal(std::optional<int64_t>{});
		deluge::modulation::followPendingStructure(*f.song).finish();
		expect(sorted(compiled(cables_of(f)))).to_equal(sorted(listed(cables_of(f))));
		expect(actionLogger.revert(AFTER, false, false)).to_be_true();
		expect(listed(cables_of(f))).to_contain(depth_of(kCutoff.source, params::LOCAL_LPF_FREQ));
		expect(model_offset(f, kCutoff.source, params::LOCAL_LPF_FREQ)).to_equal(std::optional<int64_t>{0});
		deluge::modulation::followPendingStructure(*f.song).finish();
		expect(sorted(compiled(cables_of(f)))).to_equal(sorted(listed(cables_of(f))));
		actionLogger.deleteAllLogs();
		deluge::app::take_down_uis();
	});

	it("undoes and redoes a cable removal, its depth lane back", _ {
		spec::SongFixture f = spec::make_synth_song();
		make_cable(f, kCutoff.source, params::LOCAL_LPF_FREQ, 0x01000000);
		const std::optional<Recorded> before = recorded(f, kCutoff.source, params::LOCAL_LPF_FREQ);
		expect(before.has_value()).to_be_true();
		deluge::app::change_root(deluge::ui::scenes::root_kind::kSession);
		actionLogger.deleteAllLogs();
		const std::optional<size_t> index =
		    deluge::edits::cables::index_in(cables_of(f).cableList(), kCutoff.source, kCutoff.target);
		deluge::edits::EditCable remove = deluge::edits::EditCable::remove(owner_of(f), index.value_or(0));
		expect(apply(f, remove)).to_equal(Error::NONE);
		expect(inverses_in(actionLogger.firstAction[BEFORE])).to_equal(size_t{0});
		expect(recorded(f, kCutoff.source, params::LOCAL_LPF_FREQ).has_value()).to_be_false();
		expect(actionLogger.revert(BEFORE, false, false)).to_be_true();
		const std::optional<Recorded> back = recorded(f, kCutoff.source, params::LOCAL_LPF_FREQ);
		expect(back.has_value()).to_be_true();
		expect(back ? back->amount : 0).to_equal(before ? before->amount : -1);
		deluge::modulation::followPendingStructure(*f.song).finish();
		expect(sorted(compiled(cables_of(f)))).to_equal(sorted(listed(cables_of(f))));
		expect(actionLogger.revert(AFTER, false, false)).to_be_true();
		expect(recorded(f, kCutoff.source, params::LOCAL_LPF_FREQ).has_value()).to_be_false();
		actionLogger.deleteAllLogs();
		deluge::app::take_down_uis();
	});

	it("undoes and redoes a reroute, the depth lane under its old id again", _ {
		spec::SongFixture f = spec::make_synth_song();
		make_cable(f, kCutoff.source, params::LOCAL_LPF_FREQ, 0x01000000);
		const std::optional<Recorded> before = recorded(f, kCutoff.source, params::LOCAL_LPF_FREQ);
		deluge::app::change_root(deluge::ui::scenes::root_kind::kSession);
		actionLogger.deleteAllLogs();
		const std::optional<size_t> index =
		    deluge::edits::cables::index_in(cables_of(f).cableList(), kCutoff.source, kCutoff.target);
		deluge::edits::EditCable reroute =
		    deluge::edits::EditCable::reroute(owner_of(f), index.value_or(0), just(params::LOCAL_PITCH_ADJUST));
		expect(apply(f, reroute)).to_equal(Error::NONE);
		expect(inverses_in(actionLogger.firstAction[BEFORE])).to_equal(size_t{0});
		expect(recorded(f, kCutoff.source, params::LOCAL_PITCH_ADJUST).has_value()).to_be_true();
		expect(actionLogger.revert(BEFORE, false, false)).to_be_true();
		const std::optional<Recorded> back = recorded(f, kCutoff.source, params::LOCAL_LPF_FREQ);
		expect(back ? back->amount : 0).to_equal(before ? before->amount : -1);
		expect(recorded(f, kCutoff.source, params::LOCAL_PITCH_ADJUST).has_value()).to_be_false();
		expect(actionLogger.revert(AFTER, false, false)).to_be_true();
		const std::optional<Recorded> moved = recorded(f, kCutoff.source, params::LOCAL_PITCH_ADJUST);
		expect(moved ? moved->amount : 0).to_equal(before ? before->amount : -1);
		expect(recorded(f, kCutoff.source, params::LOCAL_LPF_FREQ).has_value()).to_be_false();
		actionLogger.deleteAllLogs();
		deluge::app::take_down_uis();
	});

	it("undoes and redoes a polarity flip", _ {
		spec::SongFixture f = spec::make_synth_song();
		make_cable(f, PatchSource::LfoGlobal1, params::LOCAL_PITCH_ADJUST, 0x01000000);
		deluge::app::change_root(deluge::ui::scenes::root_kind::kSession);
		actionLogger.deleteAllLogs();
		deluge::edits::SetCablePolarity flip{cable(f, PatchSource::LfoGlobal1, params::LOCAL_PITCH_ADJUST), Polarity::Unipolar};
		expect(apply(f, flip)).to_equal(Error::NONE);
		expect(inverses_in(actionLogger.firstAction[BEFORE])).to_equal(size_t{0});
		expect(actionLogger.revert(BEFORE, false, false)).to_be_true();
		expect(recorded(f, PatchSource::LfoGlobal1, params::LOCAL_PITCH_ADJUST)->polarity).to_equal(Polarity::Bipolar);
		expect(engine_cable(f, PatchSource::LfoGlobal1, params::LOCAL_PITCH_ADJUST)->polarity).to_equal(Polarity::Bipolar);
		expect(actionLogger.revert(AFTER, false, false)).to_be_true();
		expect(recorded(f, PatchSource::LfoGlobal1, params::LOCAL_PITCH_ADJUST)->polarity).to_equal(Polarity::Unipolar);
		actionLogger.deleteAllLogs();
		deluge::app::take_down_uis();
	});

	it("undoes a cable add after a value no step holds moved another cable's depth lane", _ {
		spec::SongFixture f = spec::make_synth_song();
		make_cable(f, PatchSource::LfoGlobal1, params::LOCAL_PITCH_ADJUST, 0x01000000);
		deluge::app::change_root(deluge::ui::scenes::root_kind::kSession);
		actionLogger.deleteAllLogs();
		deluge::edits::EditCable add = deluge::edits::EditCable::add(owner_of(f), kCutoff);
		expect(apply(f, add)).to_equal(Error::NONE);
		{
			const deluge::project::LaneWriteScope scope{deluge::project::LaneWrite::Runtime};
			f.song->project.resolve_param(cable(f, PatchSource::LfoGlobal1, params::LOCAL_PITCH_ADJUST), deluge::edits::recorder())->clip_offset = 12345;
		}
		expect(actionLogger.revert(BEFORE, false, false)).to_be_true();
		expect(listed(cables_of(f))).not_().to_contain(depth_of(kCutoff.source, params::LOCAL_LPF_FREQ));
		expect(model_offset(f, PatchSource::LfoGlobal1, params::LOCAL_PITCH_ADJUST)).to_equal(std::optional<int64_t>{12345});
		actionLogger.deleteAllLogs();
		deluge::app::take_down_uis();
	});

	it("undoes a later step that automated a new cable's depth, then the add, and redoes both", _ {
		spec::SongFixture f = spec::make_synth_song();
		deluge::app::change_root(deluge::ui::scenes::root_kind::kSession);
		actionLogger.deleteAllLogs();
		deluge::edits::EditCable add = deluge::edits::EditCable::add(owner_of(f), kCutoff);
		expect(apply(f, add)).to_equal(Error::NONE);
		actionLogger.closeAction(actionLogger.getParameterChangeActionType());
		deluge::edits::SetParamValue write{cable(f, kCutoff.source, params::LOCAL_LPF_FREQ), 1 << 28,
		                                   deluge::project::WhileRecording::Record, 0, 0,
		                                   deluge::edits::SetParamValue::Resolve::EXACT};
		expect(apply(f, write)).to_equal(Error::NONE);
		const Action* newest = actionLogger.firstAction[BEFORE];
		expect(newest).not_().to_be_null();
		expect(newest != nullptr ? newest->nextAction : nullptr).not_().to_be_null(); // two steps
		expect(actionLogger.revert(BEFORE, false, false)).to_be_true();
		expect(listed(cables_of(f))).to_contain(depth_of(kCutoff.source, params::LOCAL_LPF_FREQ));
		expect(actionLogger.revert(BEFORE, false, false)).to_be_true();
		expect(listed(cables_of(f))).not_().to_contain(depth_of(kCutoff.source, params::LOCAL_LPF_FREQ));
		expect(actionLogger.revert(AFTER, false, false)).to_be_true();
		expect(actionLogger.revert(AFTER, false, false)).to_be_true();
		expect(deluge::players::shownValue(cables_of(f), PatchCableSet::getParamId(kCutoff.target, kCutoff.source)))
		    .to_equal(1 << 28);
		actionLogger.deleteAllLogs();
		deluge::app::take_down_uis();
	});

	it("undoes a strength edit that made the owner's route the clip's own, and redoes it at its strength", _ {
		spec::SongFixture f = spec::make_synth_song();
		set_route(f, PatchSource::Envelope1, params::LOCAL_LPF_RESONANCE, 0x20000000, Polarity::Unipolar);
		deluge::app::change_root(deluge::ui::scenes::root_kind::kSession);
		actionLogger.deleteAllLogs();
		deluge::edits::SetPatchCable edit{cable(f, PatchSource::Envelope1, params::LOCAL_LPF_RESONANCE), 0x30000000,
		                                  Polarity::Bipolar, deluge::project::WhileRecording::Record};
		expect(apply(f, edit)).to_equal(Error::NONE);
		expect(listed(cables_of(f))).to_contain(depth_of(PatchSource::Envelope1, params::LOCAL_LPF_RESONANCE));
		expect(inverses_in(actionLogger.firstAction[BEFORE])).to_equal(size_t{0});
		expect(actionLogger.revert(BEFORE, false, false)).to_be_true();
		expect(listed(cables_of(f))).not_().to_contain(depth_of(PatchSource::Envelope1, params::LOCAL_LPF_RESONANCE));
		expect(model_offset(f, PatchSource::Envelope1, params::LOCAL_LPF_RESONANCE)).to_equal(std::optional<int64_t>{});
		const PatchCable* route = engine_cable(f, PatchSource::Envelope1, params::LOCAL_LPF_RESONANCE);
		expect(route).not_().to_be_null(); // the owner's route plays again
		expect(route != nullptr ? cableValueForTest(cables_of(f), *route) : 0).to_equal(0x20000000);
		expect(actionLogger.revert(AFTER, false, false)).to_be_true();
		expect(listed(cables_of(f))).to_contain(depth_of(PatchSource::Envelope1, params::LOCAL_LPF_RESONANCE));
		const PatchCable* own = engine_cable(f, PatchSource::Envelope1, params::LOCAL_LPF_RESONANCE);
		expect(own != nullptr ? cableValueForTest(cables_of(f), *own) : 0).to_equal(0x30000000);
		actionLogger.deleteAllLogs();
		deluge::app::take_down_uis();
	});
	it("undoes a depth written to 0 that took its cable away, the cable and its depth back, redo and undo again", _ {
		spec::SongFixture f = spec::make_synth_song();
		alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
		f.instrument->setActiveClip(setupModelStackWithTimelineCounter(memory, f.song, f.clip));
		deluge::app::change_root(deluge::ui::scenes::root_kind::kSession);
		actionLogger.deleteAllLogs();
		expect(deluge::edits::cableDepthLaneForEdit(*f.song, owner_of(f), kCutoff.source, kCutoff.target).has_value())
		    .to_be_true();
		deluge::edits::SetParamValue write{cable(f, kCutoff.source, params::LOCAL_LPF_FREQ), 1 << 28,
		                                   deluge::project::WhileRecording::Record, 0, 0,
		                                   deluge::edits::SetParamValue::Resolve::EXACT};
		expect(apply(f, write)).to_equal(Error::NONE);
		actionLogger.closeAction(actionLogger.getParameterChangeActionType());
		deluge::edits::SetParamValue clear{cable(f, kCutoff.source, params::LOCAL_LPF_FREQ), 0,
		                                   deluge::project::WhileRecording::Record, 0, 0,
		                                   deluge::edits::SetParamValue::Resolve::EXACT};
		expect(apply(f, clear)).to_equal(Error::NONE);
		expect(listed(cables_of(f))).not_().to_contain(depth_of(kCutoff.source, params::LOCAL_LPF_FREQ));
		expect(actionLogger.revert(BEFORE, false, false)).to_be_true();
		expect(listed(cables_of(f))).to_contain(depth_of(kCutoff.source, params::LOCAL_LPF_FREQ));
		expect(deluge::players::shownValue(cables_of(f), PatchCableSet::getParamId(kCutoff.target, kCutoff.source)))
		    .to_equal(1 << 28);
		expect(actionLogger.revert(AFTER, false, false)).to_be_true();
		expect(listed(cables_of(f))).not_().to_contain(depth_of(kCutoff.source, params::LOCAL_LPF_FREQ));
		expect(actionLogger.revert(BEFORE, false, false)).to_be_true();
		deluge::modulation::publishDirtyLanes(true);
		expect(deluge::players::shownValue(cables_of(f), PatchCableSet::getParamId(kCutoff.target, kCutoff.source)))
		    .to_equal(1 << 28);
		actionLogger.deleteAllLogs();
		deluge::app::take_down_uis();
	});
	it("puts a cable a recording knob makes into the pass's step, one undo taking it back and a redo bringing it", _ {
		spec::SongFixture f = spec::make_synth_song();
		deluge::app::change_root(deluge::ui::scenes::root_kind::kSession);
		actionLogger.deleteAllLogs();
		std::optional<std::pair<int64_t, size_t>> turned;
		{
			const Recording recording;
			deluge::playback::begin_pass();
			deluge::edits::SetPatchCable turn{cable(f, kCutoff.source, params::LOCAL_LPF_FREQ), 0x10000000,
			                                  Polarity::Bipolar, deluge::project::WhileRecording::Record};
			expect(apply(f, turn)).to_equal(Error::NONE);
			deluge::modulation::commitRecording(*f.song); // the take's values land in the pass's step, as an undo lands them
			turned = lane_state(f, kCutoff.source, params::LOCAL_LPF_FREQ);
			expect(listed(cables_of(f))).to_contain(depth_of(kCutoff.source, params::LOCAL_LPF_FREQ));
			const Action* step = actionLogger.firstAction[BEFORE];
			expect(step).not_().to_be_null();
			expect(step != nullptr ? step->type : ActionType::MISC).to_equal(ActionType::RECORD);
			expect(step != nullptr ? step->nextAction : nullptr).to_be_null(); // one step
		}
		expect(actionLogger.revert(BEFORE, false, false)).to_be_true();
		expect(listed(cables_of(f))).not_().to_contain(depth_of(kCutoff.source, params::LOCAL_LPF_FREQ));
		expect(model_offset(f, kCutoff.source, params::LOCAL_LPF_FREQ)).to_equal(std::optional<int64_t>{});
		expect(actionLogger.revert(AFTER, false, false)).to_be_true();
		expect(listed(cables_of(f))).to_contain(depth_of(kCutoff.source, params::LOCAL_LPF_FREQ));
		expect(turned.has_value()).to_be_true();
		expect(lane_state(f, kCutoff.source, params::LOCAL_LPF_FREQ)).to_equal(turned); // the lane as the take left it
		actionLogger.deleteAllLogs();
		deluge::app::take_down_uis();
	});
	it("leaves an empty history empty for a cable made with steps off", _ {
		spec::SongFixture f = spec::make_synth_song();
		deluge::app::change_root(deluge::ui::scenes::root_kind::kSession);
		actionLogger.deleteAllLogs();
		actionLogger.set_steps_allowed(false);
		deluge::edits::EditCable add = deluge::edits::EditCable::add(owner_of(f), kCutoff);
		expect(apply(f, add)).to_equal(Error::NONE);
		actionLogger.set_steps_allowed(true);
		expect(listed(cables_of(f))).to_contain(depth_of(kCutoff.source, params::LOCAL_LPF_FREQ));
		expect(actionLogger.firstAction[BEFORE]).to_be_null();
		expect(actionLogger.firstAction[AFTER]).to_be_null();
		actionLogger.deleteAllLogs();
		deluge::app::take_down_uis();
	});
});

CPPSPEC_SPEC(cable_edits)
