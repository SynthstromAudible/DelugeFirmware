/// @file
/// @brief An undo step holds the versions of the param managers its edits write (the clip and backed param stores),
/// and puts them back with the engine following.

#include "app/hosts.h"
#include "definitions_cxx.hpp"
#include "memory/heaps.h"
#include "model/action/action.h"
#include "model/action/action_logger.h"
#include "model/clip/instrument_clip.h"
#include "model/consequence/consequence.h"
#include "model/consequence/consequence_edit.h"
#include "model/edits/edit.h"
#include "model/edits/record_pairs.h"
#include "model/edits/reversible_edit.h"
#include "model/edits/write_recorder.h"
#include "model/instrument/instrument.h"
#include "model/project_bridge/lane_target.h"
#include "model/project_bridge/param_store_handle.h"
#include "model/project_bridge/param_tree.h"
#include "model/song/song.h"
#include "modulation/action/action_type.h"
#include "modulation/params/param.h"
#include "modulation/params/param_set.h"
#include "modulation/patch/patch_cable_set.h"
#include "playback/move_section.h"
#include "plugin/types/param.h"
#include "project/backed_params.h"
#include "project/capture_stores.h"
#include "project/captured_versions.h"
#include "project/lane_write_scope.h"
#include "project/param_address.h"
#include "project/param_automation.h"
#include "project/shared.h"
#include "project/song.h"

#include <cstddef>
#include <cstdint>
#include <expected>
#include <functional>
#include <optional>
#include <utility>

#include "support/song_fixture.h"

#include "ui/scenes/root_kinds.h"

#include "cppspec.hpp"
#include "support/spec_main.h"

import deluge.instruments.classic.params;
import deluge.instruments.classic.patch;

namespace spec = deluge::ui::scenes::spec;
namespace params = deluge::modulation::params;
namespace project = deluge::project;
namespace ip = deluge::instruments::classic::params;
using deluge::project::LaneWrite;
using deluge::project::LaneWriteScope;

namespace {

/// @brief Runs a write; its undo is the versions of the records it writes.
class Run final : public deluge::edits::ReversibleEdit {
public:
	explicit Run(std::function<void(deluge::edits::Context&)> write) : write_{std::move(write)} {}
	std::expected<deluge::edits::Inverse, Error> apply(deluge::edits::Context& ctx) override {
		write_(ctx);
		return deluge::edits::Inverse{};
	}
	[[nodiscard]] bool versioned() const noexcept override { return true; }
	[[nodiscard]] std::size_t memory_bytes() const noexcept override { return sizeof(*this); }

private:
	std::function<void(deluge::edits::Context&)> write_;
};

/// @brief Sets a lane's clip offset; its undo is its own inverse, an edit that writes a lane and holds its own way
/// back.
class SetOffset final : public deluge::edits::ReversibleEdit {
public:
	SetOffset(project::BackedParamKey key, deluge::plugin::ParamId id, int64_t offset)
	    : key_{key}, id_{id}, offset_{offset} {}
	std::expected<deluge::edits::Inverse, Error> apply(deluge::edits::Context& ctx) override {
		project::DocAutoParam* lane =
		    ctx.model.backed_params
		        .write(key_.owner, key_.clip_id, deluge::edits::sink<deluge::project::BackedParamRecords>(ctx.model))
		        .findEngineParam(id_);
		if (lane == nullptr) {
			return std::unexpected(Error::BUG);
		}
		const int64_t was = lane->clip_offset;
		lane->clip_offset = offset_;
		return deluge::edits::make_inverse<SetOffset>(key_, id_, was);
	}
	[[nodiscard]] std::size_t memory_bytes() const noexcept override { return sizeof(*this); }

private:
	project::BackedParamKey key_;
	deluge::plugin::ParamId id_;
	int64_t offset_;
};

/// A view as the root UI for the leg's life: an undo step opens only with a view as the current UI.
struct ViewUp {
	ViewUp() { deluge::app::change_root(deluge::ui::scenes::root_kind::kSession); }
	~ViewUp() { deluge::app::take_down_uis(); }
	ViewUp(const ViewUp&) = delete;
	ViewUp& operator=(const ViewUp&) = delete;
	ViewUp(ViewUp&&) = delete;
	ViewUp& operator=(ViewUp&&) = delete;
};

bool undo() {
	return actionLogger.revert(BEFORE, false, false);
}

bool redo() {
	return actionLogger.revert(AFTER, false, false);
}

/// @brief Applies @p edit in a step of its own; the step it opened, in @p step.
Error in_new_step(Song& song, deluge::edits::ReversibleEdit& edit, Action** step = nullptr) {
	deluge::edits::Context ctx{song, song.project};
	return deluge::edits::apply(
	    ctx, edit, deluge::edits::StepOpening{.type = ActionType::MISC, .addition = ActionAddition::NOT_ALLOWED}, step);
}

/// @return The key of the fixture clip's own lanes: its instrument's, for the clip.
project::BackedParamKey clip_key(const spec::SongFixture& f) {
	return {.owner = project::OwnerId::instrument(*f.instrument->id()), .clip_id = f.clip->id()};
}

/// @return A handle on the fixture clip's lanes in @p model.
deluge::bridge::ParamStoreHandle handle_of(project::Song& model, const spec::SongFixture& f) {
	return {.model = &model, .owner = deluge::bridge::ParamOwnerKey{clip_key(f)}};
}

/// The LFO's cable to the low-pass frequency, as the model's list holds it.
project::DocCable lfo_to_lpf() {
	const deluge::instruments::classic::patch::CableRecord record{
	    .source = PatchSource::LfoGlobal1,
	    .target = deluge::instruments::classic::patch::CableTarget::param(params::LOCAL_LPF_FREQ),
	    .polarity = deluge::instruments::classic::patch::CablePolarity::Bipolar};
	return {.depth = {static_cast<uint32_t>(PatchCableSet::getParamId(record.target, record.source))},
	        .polarity = static_cast<uint8_t>(record.polarity)};
}

/// @return How many cables the fixture clip's model list holds.
std::size_t model_cables(Song& song, const spec::SongFixture& f) {
	const project::DocParamManager* set = song.project.backed_params.find(clip_key(f).owner, clip_key(f).clip_id);
	return set != nullptr ? set->cables.size() : 0;
}

/// @return How many cables the fixture clip's engine set has compiled.
std::size_t engine_cables(const spec::SongFixture& f) {
	return f.clip->paramManager.getPatchCableSet()->records().records().size();
}

/// The fixture clip's low-pass frequency lane.
project::ParamAddress lpf_of(const spec::SongFixture& f) {
	const project::BackedParamKey key = clip_key(f);
	return {.owner = key.owner, .space = project::ParamSpace::ENGINE, .id = ip::kLpfFrequency, .clip_id = key.clip_id};
}

/// @return The pair of @p step's lane record for @p address, or null.
const project::VersionPair<project::ParamAddress, project::DocAutoParam>*
lane_pair_of(Action* step, const project::ParamAddress& address) {
	for (Consequence* c = step != nullptr ? step->firstConsequence : nullptr; c != nullptr; c = c->next) {
		if (c->type != Consequence::CONSEQUENCE_EDIT) {
			continue;
		}
		const auto* pairs =
		    dynamic_cast<const deluge::edits::RecordPairs*>(static_cast<ConsequenceEdit*>(c)->inverse());
		if (pairs == nullptr || !pairs->holds_lanes()) {
			continue;
		}
		for (const auto& pair : pairs->pairs().of<project::ParamLaneRecords>()) {
			if (pair.key == address) {
				return &pair;
			}
		}
	}
	return nullptr;
}

} // namespace

// clang-format off
describe param_store_undo("an undo step's param manager versions", ${
	it("undo restores the cable list and the engine follows", _ {
		spec::SongFixture f = spec::make_synth_song();
		const ViewUp view;
		actionLogger.deleteAllLogs();
		const std::pair<std::size_t, std::size_t> before{model_cables(*f.song, f), engine_cables(f)};
		Run add{[&](deluge::edits::Context& ctx) { handle_of(ctx.model, f).write_cables()->push_back(lfo_to_lpf()); }};
		expect(in_new_step(*f.song, add)).to_equal(Error::NONE);
		expect(model_cables(*f.song, f)).to_equal(before.first + 1);
		expect(undo()).to_equal(true);
		expect(std::pair{model_cables(*f.song, f), engine_cables(f)}).to_equal(before);
		actionLogger.deleteAllLogs();
	});

	it("redo writes it back", _ {
		spec::SongFixture f = spec::make_synth_song();
		const ViewUp view;
		actionLogger.deleteAllLogs();
		const std::pair<std::size_t, std::size_t> before{model_cables(*f.song, f), engine_cables(f)};
		Run add{[&](deluge::edits::Context& ctx) { handle_of(ctx.model, f).write_cables()->push_back(lfo_to_lpf()); }};
		expect(in_new_step(*f.song, add)).to_equal(Error::NONE);
		expect(undo()).to_equal(true);
		expect(redo()).to_equal(true);
		expect(std::pair{model_cables(*f.song, f), engine_cables(f)})
		    .to_equal(std::pair{before.first + 1, before.second + 1});
		actionLogger.deleteAllLogs();
	});

	it("a write after an undo writes the live version, not the one the redo step holds", _ {
		spec::SongFixture f = spec::make_synth_song();
		const ViewUp view;
		actionLogger.deleteAllLogs();
		const project::BackedParamKey key = clip_key(f);
		Run turn{[&](deluge::edits::Context& ctx) { ctx.model.resolve_param(lpf_of(f), deluge::edits::recorder())->clip_offset = 1000; }};
		Action* step = nullptr;
		expect(in_new_step(*f.song, turn, &step)).to_equal(Error::NONE);
		expect(undo()).to_equal(true);
		{
			const LaneWriteScope scope{LaneWrite::Load}; // a write no step records
			f.song->project.backed_params.write(key.owner, key.clip_id, deluge::edits::sink<deluge::project::BackedParamRecords>(f.song->project)).findEngineParam(ip::kLpfFrequency)->clip_offset = 77;
		}
		const auto* pair = lane_pair_of(step, lpf_of(f));
		expect(pair).not_().to_be_null();
		if (pair == nullptr || !pair->before) {
			return;
		}
		// The step now redoes: its before is what the redo writes back
		expect(pair->before->clip_offset).to_equal(int64_t{1000});
		expect(f.song->project.backed_params.find(key.owner, key.clip_id)->findEngineParam(ip::kLpfFrequency)->clip_offset)
		    .to_equal(int64_t{77});
		actionLogger.deleteAllLogs();
	});

	it("a set's write after an undo, its handle having read before, writes the live version", _ {
		spec::SongFixture f = spec::make_synth_song();
		const ViewUp view;
		actionLogger.deleteAllLogs();
		const project::BackedParamKey key = clip_key(f);
		PatchedParamSet* set = f.clip->paramManager.getPatchedParamSet();
		Run turn{[&](deluge::edits::Context& ctx) { ctx.model.resolve_param(lpf_of(f), deluge::edits::recorder())->clip_offset = 1000; }};
		Action* step = nullptr;
		expect(in_new_step(*f.song, turn, &step)).to_equal(Error::NONE);
		expect(set->readDocParamForKey(params::LOCAL_LPF_FREQ)->clip_offset).to_equal(int64_t{1000}); // the handle reads
		expect(undo()).to_equal(true);
		{
			const LaneWriteScope scope{LaneWrite::Load}; // a write no step records
			set->findDocParamForKey(params::LOCAL_LPF_FREQ)->clip_offset = 77;
		}
		const auto* pair = lane_pair_of(step, lpf_of(f));
		expect(pair).not_().to_be_null();
		if (pair == nullptr || !pair->before) {
			return;
		}
		expect(std::tuple{pair->before->clip_offset,
		                  f.song->project.backed_params.find(key.owner, key.clip_id)->findEngineParam(ip::kLpfFrequency)->clip_offset,
		                  set->readDocParamForKey(params::LOCAL_LPF_FREQ)->clip_offset})
		    .to_equal(std::tuple{int64_t{1000}, int64_t{77}, int64_t{77}});
		actionLogger.deleteAllLogs();
	});

	it("undoes a cable add whose manager changed only in lanes since", _ {
		spec::SongFixture f = spec::make_synth_song();
		const ViewUp view;
		actionLogger.deleteAllLogs();
		const project::BackedParamKey key = clip_key(f);
		const std::pair<std::size_t, std::size_t> before{model_cables(*f.song, f), engine_cables(f)};
		Run add{[&](deluge::edits::Context& ctx) { handle_of(ctx.model, f).write_cables()->push_back(lfo_to_lpf()); }};
		expect(in_new_step(*f.song, add)).to_equal(Error::NONE);
		{
			const LaneWriteScope scope{LaneWrite::Runtime}; // a value the instrument sets as it plays: no step holds it
			f.song->project.backed_params.write(key.owner, key.clip_id, deluge::edits::sink<deluge::project::BackedParamRecords>(f.song->project)).findEngineParam(ip::kLpfFrequency)->clip_offset = 77;
		}
		expect(undo()).to_equal(true);
		expect(std::pair{model_cables(*f.song, f), engine_cables(f)}).to_equal(before);
		actionLogger.deleteAllLogs();
	});

	it("keeps a lane as it stands when a cable add is undone", _ {
		spec::SongFixture f = spec::make_synth_song();
		const ViewUp view;
		actionLogger.deleteAllLogs();
		const project::BackedParamKey key = clip_key(f);
		Run add{[&](deluge::edits::Context& ctx) { handle_of(ctx.model, f).write_cables()->push_back(lfo_to_lpf()); }};
		expect(in_new_step(*f.song, add)).to_equal(Error::NONE);
		{
			const LaneWriteScope scope{LaneWrite::Runtime}; // a value the instrument sets as it plays: no step holds it
			f.song->project.backed_params.write(key.owner, key.clip_id, deluge::edits::sink<deluge::project::BackedParamRecords>(f.song->project)).findEngineParam(ip::kLpfFrequency)->clip_offset = 77;
		}
		(void)undo();
		expect(f.song->project.backed_params.find(key.owner, key.clip_id)->findEngineParam(ip::kLpfFrequency)->clip_offset)
		    .to_equal(int64_t{77});
		actionLogger.deleteAllLogs();
	});

	it("undoes a step's cable and lane though another of the sound's lanes changed since, which keeps its value", _ {
		spec::SongFixture f = spec::make_synth_song();
		const ViewUp view;
		actionLogger.deleteAllLogs();
		const project::BackedParamKey key = clip_key(f);
		const auto lane = [&](deluge::plugin::ParamId id) {
			return f.song->project.backed_params.find(key.owner, key.clip_id)->findEngineParam(id)->clip_offset;
		};
		const std::size_t cables = model_cables(*f.song, f);
		const int64_t lpf = lane(ip::kLpfFrequency);
		Run step{[&](deluge::edits::Context& ctx) {
			handle_of(ctx.model, f).write_cables()->push_back(lfo_to_lpf());
			ctx.model.resolve_param(lpf_of(f), deluge::edits::recorder())->clip_offset = lpf + 500; // where a lane is resolved for writing, the lane store notes it
		}};
		expect(in_new_step(*f.song, step)).to_equal(Error::NONE);
		{
			const LaneWriteScope scope{LaneWrite::Runtime}; // a value the instrument sets as it plays: no step holds it
			f.song->project.backed_params.write(key.owner, key.clip_id, deluge::edits::sink<deluge::project::BackedParamRecords>(f.song->project)).findEngineParam(ip::kLpfResonance)->clip_offset = 77;
		}
		expect(undo()).to_equal(true);
		expect(std::tuple{model_cables(*f.song, f), lane(ip::kLpfFrequency), lane(ip::kLpfResonance)})
		    .to_equal(std::tuple{cables, lpf, int64_t{77}});
		actionLogger.deleteAllLogs();
	});

	it("a lane edit between two versioned steps undoes in order", _ {
		spec::SongFixture f = spec::make_synth_song();
		const ViewUp view;
		actionLogger.deleteAllLogs();
		const project::BackedParamKey key = clip_key(f);
		const std::size_t cables = model_cables(*f.song, f);
		const int64_t offset =
		    f.song->project.backed_params.find(key.owner, key.clip_id)->findEngineParam(ip::kLpfFrequency)->clip_offset;
		Run add{[&](deluge::edits::Context& ctx) { handle_of(ctx.model, f).write_cables()->push_back(lfo_to_lpf()); }};
		expect(in_new_step(*f.song, add)).to_equal(Error::NONE);
		SetOffset set{key, ip::kLpfFrequency, offset + 500};
		expect(in_new_step(*f.song, set)).to_equal(Error::NONE);
		expect(undo()).to_equal(true);
		expect(undo()).to_equal(true);
		expect(std::pair{model_cables(*f.song, f),
		                 f.song->project.backed_params.find(key.owner, key.clip_id)->findEngineParam(ip::kLpfFrequency)->clip_offset})
		    .to_equal(std::pair{cables, offset});
		expect(actionLogger.history_broken()).to_equal(false);
		actionLogger.deleteAllLogs();
	});

	it("the budget counts a manager's lane entries, not its lanes' nodes", _ {
		spec::SongFixture f = spec::make_synth_song();
		const ViewUp view;
		actionLogger.deleteAllLogs();
		const project::OwnerId owner = project::OwnerId::instrument(*f.instrument->id());
		const auto manager_with = [](int32_t nodes) {
			project::DocParamManager manager;
			project::DocParamSet block;
			block.params.resize(4);
			for (int32_t pos = 0; pos < nodes; ++pos) {
				(void)block.params.front().write_nodes().insertSorted(pos, /*isDefinitelyLast=*/true);
			}
			manager.engine_params[0] = std::move(block);
			return manager;
		};
		{
			const LaneWriteScope seed{LaneWrite::Load};
			f.song->project.backed_params.put({.owner = owner, .clip_id = 9001}, manager_with(1000), deluge::edits::sink<deluge::project::BackedParamRecords>(f.song->project));
			f.song->project.backed_params.put({.owner = owner, .clip_id = 9002}, manager_with(0), deluge::edits::sink<deluge::project::BackedParamRecords>(f.song->project));
		}
		const auto grown_by = [&](uint32_t clip) {
			const std::size_t held = actionLogger.undo_memory_bytes();
			Run offset{[&](deluge::edits::Context& ctx) {
				ctx.model.backed_params.write(owner, clip, deluge::edits::sink<deluge::project::BackedParamRecords>(ctx.model)).engine_params[0]->params.front().clip_offset = 5;
			}};
			expect(in_new_step(*f.song, offset)).to_equal(Error::NONE);
			return actionLogger.undo_memory_bytes() - held;
		};
		const std::size_t heavy = grown_by(9001);
		const std::size_t light = grown_by(9002);
		expect(heavy).to_equal(light);
		actionLogger.deleteAllLogs();
		{
			const LaneWriteScope drop{LaneWrite::Load};
			f.song->project.backed_params.remove(owner, 9001, deluge::edits::sink<deluge::project::BackedParamRecords>(f.song->project));
			f.song->project.backed_params.remove(owner, 9002, deluge::edits::sink<deluge::project::BackedParamRecords>(f.song->project));
		}
	});

	it("a preset save moves a held version's offsets as it moves the live set's", _ {
		const project::OwnerId owner = project::OwnerId::instrument(5);
		const deluge::plugin::ParamId id{3};
		const auto with_offset = [&](int64_t offset) {
			project::DocParamManager manager;
			project::DocParamSet block;
			block.first = id;
			block.params.resize(1);
			block.params.front().clip_offset = offset;
			manager.engine_params[0] = std::move(block);
			return project::Shared<project::DocParamManager>::make(std::move(manager));
		};
		project::CapturedVersions versions;
		versions.of<project::BackedParamRecords>().push_back(
		    {.key = {.owner = owner, .clip_id = 1}, .before = with_offset(10), .after = with_offset(20)});
		deluge::edits::RecordPairs pairs{std::move(versions)};
		project::DocBaselines saved_from;
		saved_from.params[id] = 100;
		// The save takes the baseline to 0: each offset gains the 100 the baseline gave up
		pairs.keep_values({.owner = owner, .clip_id = 1}, saved_from, project::DocBaselines{});
		const auto& held = pairs.pairs().of<project::BackedParamRecords>();
		expect(std::pair{held[0].before->engine_params[0]->params.front().clip_offset,
		                 held[0].after->engine_params[0]->params.front().clip_offset})
		    .to_equal(std::pair{int64_t{110}, int64_t{120}});
	});

	it("docForParam with no entry makes the tree entry, never a store of the set's own", _ {
		spec::SongFixture f = spec::make_synth_song();
		const ViewUp view;
		actionLogger.deleteAllLogs();
		const project::BackedParamKey key = clip_key(f);
		{
			const LaneWriteScope drop{LaneWrite::Load}; // the entry gone, the set still bound to its key
			f.song->project.backed_params.remove(key.owner, *key.clip_id, deluge::edits::sink<deluge::project::BackedParamRecords>(f.song->project));
		}
		PatchedParamSet* set = f.clip->paramManager.getPatchedParamSet();
		Run write{[&](deluge::edits::Context& /*ctx*/) {
			(void)set->docForParam(params::LOCAL_LPF_FREQ)->write_nodes().insertSorted(7);
		}};
		expect(in_new_step(*f.song, write)).to_equal(Error::NONE);
		const project::DocParamManager* made = f.song->project.backed_params.find(key.owner, key.clip_id);
		const project::DocAutoParam* lane = made != nullptr ? made->findEngineParam(ip::kLpfFrequency) : nullptr;
		expect(std::pair{lane != nullptr ? lane->nodes().size() : 0UZ, set->domStoreIsExternal()})
		    .to_equal(std::pair{1UZ, true});
		actionLogger.deleteAllLogs();
	});

	it("a playhead move reads a lane a step holds without copying its manager, allocating nothing", _ {
		spec::SongFixture f = spec::make_synth_song();
		const ViewUp view;
		actionLogger.deleteAllLogs();
		const project::BackedParamKey key = clip_key(f);
		PatchedParamSet* set = f.clip->paramManager.getPatchedParamSet();
		Run write{[&](deluge::edits::Context& /*ctx*/) {
			(void)set->docForParam(params::LOCAL_LPF_FREQ)->write_nodes().insertSorted(7);
		}};
		expect(in_new_step(*f.song, write)).to_equal(Error::NONE);
		const project::DocParamManager* held = f.song->project.backed_params.find(key.owner, key.clip_id);
		const uint32_t before = deluge::memory::maskedAllocations();
		const project::DocAutoParam* read = nullptr;
		{
			const deluge::playback::MoveSection move{"param_store_undo_spec"};
			deluge::bridge::LaneTarget lane{};
			lane.collection = set;
			lane.param_id = params::LOCAL_LPF_FREQ;
			read = deluge::bridge::doc_of(lane);
		}
		expect(std::tuple{deluge::memory::maskedAllocations() - before,
		                  f.song->project.backed_params.find(key.owner, key.clip_id) == held,
		                  read != nullptr ? read->nodes().size() : 0UZ})
		    .to_equal(std::tuple{0U, true, 1UZ});
		actionLogger.deleteAllLogs();
	});

	it("a control's read of a lane a step holds copies no manager", _ {
		spec::SongFixture f = spec::make_synth_song();
		const ViewUp view;
		actionLogger.deleteAllLogs();
		const project::BackedParamKey key = clip_key(f);
		PatchedParamSet* set = f.clip->paramManager.getPatchedParamSet();
		Run write{[&](deluge::edits::Context& /*ctx*/) {
			(void)set->docForParam(params::LOCAL_LPF_FREQ)->write_nodes().insertSorted(7);
		}};
		expect(in_new_step(*f.song, write)).to_equal(Error::NONE);
		const project::DocParamManager* held = f.song->project.backed_params.find(key.owner, key.clip_id);
		const project::ParamAddress address{
		    .owner = key.owner, .space = project::ParamSpace::ENGINE, .id = ip::kLpfFrequency, .clip_id = key.clip_id};
		const project::DocAutoParam* lane = f.song->project.read_param(address);
		expect(std::pair{lane != nullptr ? lane->nodes().size() : 0UZ,
		                 f.song->project.backed_params.find(key.owner, key.clip_id) == held})
		    .to_equal(std::pair{1UZ, true});
		actionLogger.deleteAllLogs();
	});
});
// clang-format on

DELUGE_SPEC(param_store_undo_spec, param_store_undo)
