// Reset Param Values returns the set the menu edits to its owner's baselines: one undo step of its own, undone to the
// values and cables it changed, redone to the reset; refused with nothing changed while the arrangement records; and a
// reset that changes nothing opens no step, keeping what there is to redo. It resets that set alone: a kit's selected
// row, not its other rows.

#include "app/hosts.h"
#include "definitions_cxx.hpp"
#include "model/action/action.h"
#include "model/action/action_logger.h"
#include "model/baselines.h"
#include "model/clip/instrument_clip.h"
#include "model/edits/cable_model.h"
#include "model/edits/edit.h"
#include "model/edits/reset_param_values.h"
#include "model/edits/reversible_edit.h"
#include "model/edits/set_param_value.h"
#include "model/edits/set_patch_cable.h"
#include "model/edits/set_song_settings.h"
#include "model/edits/write_recorder.h"
#include "model/project_bridge/patch_cable_words.h"
#include "model/song/song.h"
#include "modulation/action/action_type.h"
#include "modulation/params/param.h"
#include "modulation/params/structure_follow.h"
#include "modulation/patch/patch_cable.h"
#include "modulation/patch/patch_cable_set.h"
#include "playback/playback_handler.h"
#include "ports/menu_view_of.h"
#include "ports/session_root.h"
#include "processing/sound/sound_drum.h"
#include "processing/sound/sound_instrument.h"
#include "project/baselines.h"
#include "project/capture_stores.h"
#include "project/lane_write_scope.h"
#include "project/owner_key.h"
#include "project/param_address.h"
#include "project/param_automation.h"
#include "project/while_recording.h"
#include "storage/document_format.h"
#include "support/menu_context.h"
#include "support/song_fixture.h"
#include "support/song_load.h"
#include "ui/scenes/menu/node.h"
#include "ui/scenes/menu/nodes/roots.h"
#include "ui/scenes/menu/nodes/sound_actions.h"
#include "ui/scenes/root_kinds.h"
#include "util/structural_edit_probe.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>

#include "cppspec.hpp"

import deluge.instruments.classic.params;
import deluge.instruments.classic.patch;

using namespace deluge::ui::scenes;
using deluge::project::OwnerId;
using deluge::project::OwnerKey;
using deluge::project::ParamAddress;
namespace ip = deluge::instruments::classic::params;
namespace params = deluge::modulation::params;

namespace {

constexpr int32_t kBaseline = 0x10000000;
constexpr int32_t kRoute = 0x20000000;

OwnerKey key_of(const spec::SongFixture& f) {
	return {.owner = OwnerId::instrument(*f.instrument->id()), .clip_id = f.clip->id()};
}

ParamAddress lpf_of(const OwnerKey& key) {
	return {.owner = key.owner,
	        .space = deluge::project::ParamSpace::ENGINE,
	        .id = ip::kLpfFrequency,
	        .clip_id = key.clip_id};
}

ParamAddress resonance_cable(const OwnerKey& key) {
	return {.owner = key.owner,
	        .space = deluge::project::ParamSpace::ENGINE,
	        .id = deluge::bridge::cable_depth(
	            PatchSource::Envelope1,
	            deluge::instruments::classic::patch::CableTarget::param(params::LOCAL_LPF_RESONANCE)),
	        .clip_id = key.clip_id};
}

deluge::edits::Context context_of(Song& song) {
	return {song, song.project};
}

Error set(Song& song, const ParamAddress& address, int32_t value) {
	deluge::edits::Context ctx = context_of(song);
	deluge::edits::SetParamValue edit{address, value, deluge::project::WhileRecording::Record};
	return deluge::edits::apply(ctx, edit);
}

/// The filter frequency's clip value in the model at @p key, over the owner's baseline; nullopt where it holds none.
std::optional<int64_t> lpf_value(Song& song, const OwnerKey& key) {
	const deluge::project::DocParamManager* set = song.project.backed_params.find(key.owner, key.clip_id);
	const deluge::project::DocAutoParam* lane = set != nullptr ? set->findEngineParam(ip::kLpfFrequency) : nullptr;
	if (lane == nullptr) {
		return std::nullopt;
	}
	return deluge::project::clip_value(song.project.baselines.param(key.owner, ip::kLpfFrequency), *lane);
}

/// The polarity of the clip's own cable from envelope 1 to the resonance, or nullopt where its list lacks it.
std::optional<uint8_t> own_cable(Song& song, const OwnerKey& key) {
	const deluge::project::DocParamManager* set = song.project.backed_params.find(key.owner, key.clip_id);
	if (set == nullptr) {
		return std::nullopt;
	}
	const uint32_t word = deluge::bridge::cable_word(
	    PatchSource::Envelope1, deluge::instruments::classic::patch::CableTarget::param(params::LOCAL_LPF_RESONANCE));
	for (const deluge::project::DocCable& cable : set->cables) {
		if (cable.depth.value == word) {
			return cable.polarity;
		}
	}
	return std::nullopt;
}

/// The clip offset of the clip's own lane of the cable from envelope 1 to the resonance, at @p key; 0 where the clip
/// holds the cable with no lane of its own, nullopt where its list lacks the cable.
std::optional<int64_t> cable_offset(Song& song, const OwnerKey& key) {
	if (!own_cable(song, key)) {
		return std::nullopt;
	}
	const deluge::project::DocParamManager* set = song.project.backed_params.find(key.owner, key.clip_id);
	const deluge::plugin::ParamId depth = resonance_cable(key).id;
	for (const deluge::project::DocCableDepth& lane : set->cable_depths) {
		if (lane.depth == depth) {
			return lane.amount.clip_offset;
		}
	}
	return 0;
}

/// A synth whose filter frequency has baseline kBaseline and a clip value away from it, and whose clip holds a cable
/// its owner has no route for; the undo history empty.
spec::SongFixture edited_synth() {
	spec::SongFixture f = spec::make_synth_song();
	spec::make_current(f.song);
	{
		const deluge::project::LaneWriteScope seed{deluge::project::LaneWrite::Fresh}; // the spec's seed
		deluge::model::set_baseline(*f.song, key_of(f).owner, ip::kLpfFrequency, kBaseline);
	}
	(void)set(*f.song, lpf_of(key_of(f)), kBaseline + 0x01000000);
	deluge::edits::Context ctx = context_of(*f.song);
	deluge::edits::SetPatchCable cable{resonance_cable(key_of(f)), 0x02000000, Polarity::Unipolar,
	                                   deluge::project::WhileRecording::Record};
	(void)deluge::edits::apply(ctx, cable);
	deluge::modulation::followPendingStructure(*f.song).finish();
	actionLogger.deleteAllLogs();
	return f;
}

Error reset(Song& song, const OwnerKey& key) {
	deluge::edits::Context ctx = context_of(song);
	return deluge::edits::reset_param_values(ctx, key);
}

/// Where @p node sits among @p children, or nullopt.
std::optional<std::size_t> position(std::span<const deluge::ui::scenes::menu::Node* const> children,
                                    const deluge::ui::scenes::menu::Node& node) {
	const auto at = std::ranges::find(children, &node);
	return at == children.end() ? std::nullopt : std::optional{static_cast<std::size_t>(at - children.begin())};
}

} // namespace

// clang-format off
describe reset_param_values("Reset Param Values", ${
	it("is listed in each Actions menu at #5425's place, the song's in an Actions menu of its own first", _ {
		namespace nodes = deluge::ui::scenes::menu::nodes;
		const deluge::ui::scenes::menu::Node& item = nodes::kResetParamValues;
		expect(position(nodes::kActionsChildren, item)).to_equal(std::optional<std::size_t>{3});
		expect(position(nodes::kDrumActionsChildren, item)).to_equal(std::optional<std::size_t>{3});
		expect(position(nodes::kMidiOrCvActionsChildren, item)).to_equal(std::optional<std::size_t>{1});
		expect(position(nodes::kAudioClipActionsChildren, item)).to_equal(std::optional<std::size_t>{1});
		expect(position(nodes::kKitFxActionsChildren, item)).to_equal(std::optional<std::size_t>{1});
		expect(position(nodes::kSongRootChildren, nodes::kSongActions)).to_equal(std::optional<std::size_t>{0});
		expect(position(nodes::kSongActionsChildren, item)).to_equal(std::optional<std::size_t>{0});
	});
	it("is listed where the menu edits a set with params, and not on a CV track", _ {
		spec::SongFixture synth = spec::make_synth_song();
		spec::make_current(synth.song);
		const deluge::ui::scenes::menu::MenuContext on_synth =
		    spec::ctx_of(*synth.song, deluge::gui::menuViewOf(synth.clip), 0, false, false, false, false);
		expect(deluge::ui::scenes::menu::nodes::reset_param_values_relevant(on_synth)).to_equal(true);
		spec::SongFixture cv = spec::make_cv_song();
		spec::make_current(cv.song);
		const deluge::ui::scenes::menu::MenuContext on_cv =
		    spec::ctx_of(*cv.song, deluge::gui::menuViewOf(cv.clip), 0, false, false, false, false);
		expect(deluge::ui::scenes::menu::nodes::reset_param_values_relevant(on_cv)).to_equal(false);
	});

	it("returns the clip's values to its owner's baselines as one undo step", _ {
		spec::SongFixture f = edited_synth();
		expect(lpf_value(*f.song, key_of(f))).to_equal(std::optional<int64_t>{kBaseline + 0x01000000});
		expect(reset(*f.song, key_of(f))).to_equal(Error::NONE);
		expect(lpf_value(*f.song, key_of(f))).to_equal(std::optional<int64_t>{kBaseline});
		expect(own_cable(*f.song, key_of(f))).to_equal(std::optional<uint8_t>{});
		expect(actionLogger.firstAction[BEFORE]).not_().to_be_null();
		if (actionLogger.firstAction[BEFORE] != nullptr) {
			expect(actionLogger.firstAction[BEFORE]->type).to_equal(ActionType::MISC);
			expect(actionLogger.firstAction[BEFORE]->nextAction).to_be_null();
		}
	});

	it("undoes to the values and a removed cable with its polarity, and redoes the reset", _ {
		spec::SongFixture f = edited_synth();
		expect(own_cable(*f.song, key_of(f))).to_equal(std::optional<uint8_t>{0});
		expect(reset(*f.song, key_of(f))).to_equal(Error::NONE);
		actionLogger.revert(BEFORE);
		expect(lpf_value(*f.song, key_of(f))).to_equal(std::optional<int64_t>{kBaseline + 0x01000000});
		expect(own_cable(*f.song, key_of(f))).to_equal(std::optional<uint8_t>{0});
		PatchCableSet& cables = *f.clip->paramManager.getPatchCableSet();
		expect(cables.getPatchCableIndex(PatchSource::Envelope1, deluge::instruments::classic::patch::CableTarget::param(params::LOCAL_LPF_RESONANCE)))
		    .not_().to_equal(uint8_t{255});
		actionLogger.revert(AFTER);
		expect(lpf_value(*f.song, key_of(f))).to_equal(std::optional<int64_t>{kBaseline});
		expect(own_cable(*f.song, key_of(f))).to_equal(std::optional<uint8_t>{});
		expect(cables.getPatchCableIndex(PatchSource::Envelope1, deluge::instruments::classic::patch::CableTarget::param(params::LOCAL_LPF_RESONANCE)))
		    .to_equal(uint8_t{255});
	});

	it("saves what it reset: the clip reloads at its owner's baselines, a route it held its own at the route's strength", _ {
		spec::SongFixture f = edited_synth();
		const OwnerKey key = key_of(f);
		const deluge::plugin::ParamId depth = resonance_cable(key).id;
		{
			const deluge::project::LaneWriteScope seed{deluge::project::LaneWrite::Fresh}; // the spec's seed
			(*f.song->project.baselines.by_owner.write(key.owner, deluge::edits::sink<deluge::project::BaselineRecords>(f.song->project))).routes[depth] =
			    deluge::project::RouteBaseline{.amount = kRoute, .polarity = 0};
		}
		deluge::model::follow_baselines(*f.song, key.owner);
		deluge::modulation::followPendingStructure(*f.song).finish();
		expect(reset(*f.song, key)).to_equal(Error::NONE);

		Song* again = spec::load_song(spec::saved_json(*f.song), deluge::storage::DocumentFormat::JSON);
		expect(again).not_().to_be_null();
		SoundInstrument* synth = again != nullptr ? spec::first_synth(*again) : nullptr;
		Clip* clip = synth != nullptr ? synth->getActiveClip() : nullptr;
		expect(clip).not_().to_be_null();
		if (clip == nullptr) {
			return;
		}
		const OwnerKey reloaded{.owner = OwnerId::instrument(*synth->id()), .clip_id = clip->id()};
		expect(lpf_value(*again, reloaded)).to_equal(std::optional<int64_t>{kBaseline});
		expect(again->project.baselines.route(reloaded.owner, depth).amount).to_equal(kRoute);
		expect(cable_offset(*again, reloaded)).to_equal(std::optional<int64_t>{0});
	});

	it("holds the render off while it and its undo reshape the set's lanes", _ {
		spec::SongFixture f = edited_synth();
		const auto noted = [] { return deluge::notedStructuralEdits(deluge::StructuralContainer::PARAM_STORE); };
		const uint32_t before_reset = noted();
		expect(reset(*f.song, key_of(f))).to_equal(Error::NONE);
		expect(noted()).to_be_greater_than(before_reset);
		const uint32_t before_undo = noted();
		actionLogger.revert(BEFORE);
		expect(noted()).to_be_greater_than(before_undo);
	});

	it("undoes the removal of a route the clip held at no strength", _ {
		spec::SongFixture f = edited_synth();
		const OwnerKey key = key_of(f);
		// The clip patches LFO 2 to the filter, at no strength; its owner has no such route
		const deluge::instruments::classic::patch::CableTarget filter = deluge::instruments::classic::patch::CableTarget::param(params::LOCAL_LPF_FREQ);
		const ParamAddress at{.owner = key.owner, .clip_id = key.clip_id};
		expect(deluge::edits::cables::add(*f.song, at,
		                                  {.source = PatchSource::LfoGlobal2,
		                                   .target = filter,
		                                   .polarity = deluge::instruments::classic::patch::CablePolarity::Bipolar})
		           .has_value())
		    .to_equal(true);
		deluge::modulation::followPendingStructure(*f.song).finish();
		actionLogger.deleteAllLogs();
		PatchCableSet& cables = *f.clip->paramManager.getPatchCableSet();
		expect(cables.getPatchCableIndex(PatchSource::LfoGlobal2, filter)).not_().to_equal(uint8_t{255});
		expect(reset(*f.song, key)).to_equal(Error::NONE);
		expect(cables.getPatchCableIndex(PatchSource::LfoGlobal2, filter)).to_equal(uint8_t{255});
		actionLogger.revert(BEFORE);
		expect(cables.getPatchCableIndex(PatchSource::LfoGlobal2, filter)).not_().to_equal(uint8_t{255});
	});

	it("keeps what there is to redo when it refuses", _ {
		spec::SongFixture f = edited_synth();
		const OwnerKey key = key_of(f);
		deluge::app::change_root(deluge::ui::scenes::root_kind::kSession);
		expect(set(*f.song, lpf_of(key), kBaseline + 0x02000000)).to_equal(Error::NONE);
		actionLogger.closeAction(ActionType::MISC);
		actionLogger.revert(BEFORE);
		expect(lpf_value(*f.song, key)).to_equal(std::optional<int64_t>{kBaseline + 0x01000000});
		const RecordingMode before = playbackHandler.recording;
		playbackHandler.recording = RecordingMode::ARRANGEMENT;
		const Error error = reset(*f.song, key);
		playbackHandler.recording = before;
		expect(error).not_().to_equal(Error::NONE);
		actionLogger.revert(AFTER);
		expect(lpf_value(*f.song, key)).to_equal(std::optional<int64_t>{kBaseline + 0x02000000});
		actionLogger.deleteAllLogs();
		deluge::app::take_down_uis();
	});

	it("refuses with nothing changed while the arrangement records", _ {
		spec::SongFixture f = edited_synth();
		const RecordingMode before = playbackHandler.recording;
		playbackHandler.recording = RecordingMode::ARRANGEMENT;
		const Error error = reset(*f.song, key_of(f));
		playbackHandler.recording = before;
		expect(error).not_().to_equal(Error::NONE);
		expect(lpf_value(*f.song, key_of(f))).to_equal(std::optional<int64_t>{kBaseline + 0x01000000});
		expect(own_cable(*f.song, key_of(f))).to_equal(std::optional<uint8_t>{0});
	});

	it("opens no step for a reset that changes nothing, keeping what there is to redo", _ {
		spec::SongFixture f = edited_synth();
		expect(reset(*f.song, key_of(f))).to_equal(Error::NONE);
		// An edit of something else, undone: there is something to redo, and the set is still at its baselines
		deluge::edits::Context ctx = context_of(*f.song);
		deluge::edits::SetSongSettings swing{[](Song& song) { song.setSwingAmount(12); }};
		expect(deluge::edits::apply(ctx, swing,
		                            deluge::edits::StepOpening{.type = ActionType::MISC,
		                                                       .addition = ActionAddition::NOT_ALLOWED,
		                                                       .require_step = true,
		                                                       .from_menu = true}))
		    .to_equal(Error::NONE);
		actionLogger.revert(BEFORE);
		expect(lpf_value(*f.song, key_of(f))).to_equal(std::optional<int64_t>{kBaseline});
		expect(actionLogger.firstAction[AFTER]).not_().to_be_null();
		expect(reset(*f.song, key_of(f))).to_equal(Error::NONE);
		expect(actionLogger.firstAction[AFTER]).not_().to_be_null();
	});

	it("resets the song's set with the tempo it moved, and undoes both as one step", _ {
		spec::SongFixture f = spec::make_synth_song();
		spec::make_current(f.song);
		const OwnerKey song_key{.owner = OwnerId::song()};
		deluge::edits::set_tempo_bpm(*f.song, 97.0F,
		                             {.type = ActionType::TEMPO_CHANGE, .addition = ActionAddition::NOT_ALLOWED});
		actionLogger.deleteAllLogs();
		const uint64_t before = f.song->project.settings.get()->samples_per_timer_tick_big;
		expect(reset(*f.song, song_key)).to_equal(Error::NONE);
		expect(f.song->project.settings.get()->samples_per_timer_tick_big).not_().to_equal(before);
		expect(playbackHandler.clock().samples_per_timer_tick_big)
		    .to_equal(f.song->project.settings.get()->samples_per_timer_tick_big);
		actionLogger.revert(BEFORE);
		expect(f.song->project.settings.get()->samples_per_timer_tick_big).to_equal(before);
		expect(playbackHandler.clock().samples_per_timer_tick_big).to_equal(before);
		expect(actionLogger.firstAction[BEFORE]).to_be_null();
	});

	it("resets the selected drum's row only", _ {
		spec::SongFixture f = spec::make_kit_song();
		spec::make_current(f.song);
		auto* first = spec::add_drum<SoundDrum>(f);
		auto* second = spec::add_drum<SoundDrum>(f);
		const OwnerKey first_key{.owner = OwnerId::drum(*first->id()), .clip_id = f.clip->id()};
		const OwnerKey second_key{.owner = OwnerId::drum(*second->id()), .clip_id = f.clip->id()};
		expect(set(*f.song, lpf_of(first_key), 0x01230000)).to_equal(Error::NONE);
		expect(set(*f.song, lpf_of(second_key), 0x04560000)).to_equal(Error::NONE);
		actionLogger.deleteAllLogs();
		expect(reset(*f.song, first_key)).to_equal(Error::NONE);
		expect(lpf_value(*f.song, first_key)).to_equal(std::optional<int64_t>{f.song->project.baselines.param(first_key.owner, ip::kLpfFrequency)});
		expect(lpf_value(*f.song, second_key)).to_equal(std::optional<int64_t>{0x04560000});
	});
});
// clang-format on

CPPSPEC_SPEC(reset_param_values)
