/// @file
/// @brief A param lane's undo is a version pair of the lane store (project::ParamLaneRecords): noted once per lane per
/// step where the lane is resolved for writing, refused where the lane changed behind its step.

#include "app/hosts.h"
#include "definitions_cxx.hpp"
#include "host/chains/params.h"
#include "memory/heaps.h"
#include "model/action/action.h"
#include "model/action/action_logger.h"
#include "model/consequence/consequence.h"
#include "model/consequence/consequence_edit.h"
#include "model/edits/commit.h"
#include "model/edits/delete_param_automation.h"
#include "model/edits/edit.h"
#include "model/edits/record_pairs.h"
#include "model/edits/recording.h"
#include "model/edits/reversible_edit.h"
#include "model/edits/set_clip_value.h"
#include "model/edits/shift_lane.h"
#include "model/edits/write_recorder.h"
#include "model/project_bridge/lane_access.h"
#include "model/project_bridge/lane_target.h"
#include "model/project_bridge/param_stack.h"
#include "model/song/song.h"
#include "modulation/action/action_type.h"
#include "modulation/automation/lane_ops.h"
#include "modulation/automation/working_copies.h"
#include "project/capture_stores.h"
#include "project/lane_write_scope.h"
#include "project/node_state.h"
#include "project/param_address.h"
#include "project/param_automation.h"
#include "project/param_node.h"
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

import deluge.project.transaction;

namespace spec = deluge::ui::scenes::spec;
namespace project = deluge::project;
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

/// The song's own volume lane.
constexpr project::ParamAddress kVolume{.owner = project::OwnerId::song(),
                                        .space = project::ParamSpace::ENGINE,
                                        .id = deluge::host::chains::param::kVolume};

/// The song's own pan lane.
constexpr project::ParamAddress kPan{
    .owner = project::OwnerId::song(), .space = project::ParamSpace::ENGINE, .id = deluge::host::chains::param::kPan};

/// @return The song volume lane's clip offset.
int64_t volume_offset(Song& song) {
	return song.project.read_param(kVolume)->clip_offset;
}

/// @return @p step's lane record (RecordPairs::holds_lanes), or null.
const deluge::edits::RecordPairs* lane_record_of(const Action* step) {
	for (const Consequence* c = step != nullptr ? step->firstConsequence : nullptr; c != nullptr; c = c->next) {
		if (c->type != Consequence::CONSEQUENCE_EDIT) {
			continue;
		}
		const auto* pairs =
		    dynamic_cast<const deluge::edits::RecordPairs*>(static_cast<const ConsequenceEdit*>(c)->inverse());
		if (pairs != nullptr && pairs->holds_lanes()) {
			return pairs;
		}
	}
	return nullptr;
}

/// @return How many lane pairs @p step holds.
std::size_t lane_pairs_in(const Action* step) {
	const deluge::edits::RecordPairs* record = lane_record_of(step);
	return record != nullptr ? record->pairs().of<project::ParamLaneRecords>().size() : 0;
}

/// @return The bytes @p step's lane record counts, or 0.
std::size_t pair_bytes_of(const Action* step) {
	const deluge::edits::RecordPairs* record = lane_record_of(step);
	return record != nullptr ? record->memory_bytes() : 0;
}

/// @brief Gives the song volume lane two nodes, in a step of its own the history keeps.
/// @return The song volume lane's node positions.
std::vector<int32_t> node_positions(Song& song) {
	std::vector<int32_t> positions;
	if (const project::DocAutoParam* lane = song.project.read_param(kVolume)) {
		for (const auto& node : lane->nodes()) {
			positions.push_back(node.pos);
		}
	}
	return positions;
}

void automate_volume_kept(Song& song) {
	Run nodes{[&](deluge::edits::Context& ctx) {
		project::ParamNodeVector& written = ctx.model.resolve_param(kVolume, deluge::edits::recorder())->write_nodes();
		for (const int32_t pos : {0, 48}) {
			if (const auto at = written.insertSorted(pos)) {
				written[*at].pos = pos;
				written[*at].set_offset(pos == 0 ? 0x10000000 : 0x30000000);
			}
		}
	}};
	(void)in_new_step(song, nodes);
}

/// @brief Gives the song volume lane two nodes, in a step of its own that the leg then drops.
void automate_volume(Song& song) {
	Run nodes{[&](deluge::edits::Context& ctx) {
		project::ParamNodeVector& written = ctx.model.resolve_param(kVolume, deluge::edits::recorder())->write_nodes();
		for (const int32_t pos : {0, 48}) {
			if (const auto at = written.insertSorted(pos)) {
				written[*at].pos = pos;
				written[*at].set_offset(pos == 0 ? 0x10000000 : 0x30000000);
			}
		}
	}};
	(void)in_new_step(song, nodes);
	actionLogger.deleteAllLogs();
}

} // namespace

// clang-format off
describe lane_pairs("a param lane's undo as a version pair", ${
	it("holds one pair per lane however many writes a step makes", _ {
		spec::SongFixture f = spec::make_synth_song();
		const int64_t before = volume_offset(*f.song);
		deluge::project::Transaction transaction{f.song->project};
		const deluge::edits::RecordInto recording{transaction};
		{
			const LaneWriteScope scope{LaneWrite::Edit};
			f.song->project.resolve_param(kVolume, deluge::edits::recorder())->clip_offset = before + 10;
			f.song->project.resolve_param(kVolume, deluge::edits::recorder())->clip_offset = before + 20;
			f.song->project.resolve_param(kVolume, deluge::edits::recorder())->clip_offset = before + 30;
		}
		const project::CapturedVersions taken = transaction.take();
		const project::PairsOf<project::ParamLaneRecords>& pairs = taken.of<project::ParamLaneRecords>();
		expect(pairs.size()).to_equal(1UZ);
		if (pairs.size() != 1 || !pairs[0].before || !pairs[0].after) {
			return;
		}
		expect(std::pair{pairs[0].before->clip_offset, pairs[0].after->clip_offset}).to_equal(std::pair{before, before + 30});
	});

	it("drops a lane that was only read", _ {
		spec::SongFixture f = spec::make_synth_song();
		deluge::project::Transaction transaction{f.song->project};
		const deluge::edits::RecordInto recording{transaction};
		{
			const LaneWriteScope scope{LaneWrite::Edit};
			(void)f.song->project.resolve_param(kVolume, deluge::edits::recorder());
		}
		expect(transaction.take().of<project::ParamLaneRecords>().size()).to_equal(0UZ);
	});

	it("counts a lane an edit writes with no step's frame open as an edit no step holds", _ {
		spec::SongFixture f = spec::make_synth_song();
		project::reset_unheld_record_edits();
		{
			const LaneWriteScope scope{LaneWrite::Edit};
			f.song->project.resolve_param(kVolume, deluge::edits::recorder())->clip_offset += 1;
		}
		expect(project::unheld_record_edits()).to_equal(1U);
		project::reset_unheld_record_edits();
	});

	it("undoes a knob step to the lane before it, and redoes it", _ {
		spec::SongFixture f = spec::make_synth_song();
		const ViewUp view;
		actionLogger.deleteAllLogs();
		const int64_t before = volume_offset(*f.song);
		const project::NodeStateId state = f.song->project.read_param(kVolume)->node_state();
		Run turn{[&](deluge::edits::Context& ctx) {
			project::DocAutoParam& lane = *ctx.model.resolve_param(kVolume, deluge::edits::recorder());
			lane.clip_offset = before + 1000;
			lane.write_nodes().clear();
		}};
		expect(in_new_step(*f.song, turn)).to_equal(Error::NONE);
		expect(undo()).to_equal(true);
		expect(std::pair{volume_offset(*f.song), f.song->project.read_param(kVolume)->node_state()}).to_equal(std::pair{before, state});
		expect(redo()).to_equal(true);
		expect(volume_offset(*f.song)).to_equal(before + 1000);
		actionLogger.deleteAllLogs();
	});

	it("refuses a lane step's undo where the lane changed behind it", _ {
		spec::SongFixture f = spec::make_synth_song();
		const ViewUp view;
		actionLogger.deleteAllLogs();
		const int64_t before = volume_offset(*f.song);
		Run turn{[&](deluge::edits::Context& ctx) { ctx.model.resolve_param(kVolume, deluge::edits::recorder())->clip_offset = before + 1000; }};
		expect(in_new_step(*f.song, turn)).to_equal(Error::NONE);
		{
			const LaneWriteScope scope{LaneWrite::Runtime}; // a value the instrument sets as it plays: no step holds it
			f.song->project.resolve_param(kVolume, deluge::edits::recorder())->clip_offset = before + 77;
		}
		expect(undo()).to_equal(false);
		expect(volume_offset(*f.song)).to_equal(before + 77);
		actionLogger.deleteAllLogs();
	});

	it("undoes the song's own lane", _ {
		spec::SongFixture f = spec::make_synth_song();
		const ViewUp view;
		actionLogger.deleteAllLogs();
		const int64_t before = volume_offset(*f.song);
		Action* step = nullptr;
		Run turn{[&](deluge::edits::Context& ctx) { ctx.model.resolve_param(kVolume, deluge::edits::recorder())->clip_offset = before - 500; }};
		expect(in_new_step(*f.song, turn, &step)).to_equal(Error::NONE);
		expect(lane_pairs_in(step)).to_equal(1UZ);
		expect(undo()).to_equal(true);
		expect(volume_offset(*f.song)).to_equal(before);
		actionLogger.deleteAllLogs();
	});

	it("counts a lane pair's nodes in the step's budget", _ {
		spec::SongFixture f = spec::make_synth_song();
		const ViewUp view;
		actionLogger.deleteAllLogs();
		Action* bare = nullptr;
		Run offset{[&](deluge::edits::Context& ctx) { ctx.model.resolve_param(kVolume, deluge::edits::recorder())->clip_offset += 1; }};
		expect(in_new_step(*f.song, offset, &bare)).to_equal(Error::NONE);
		const std::size_t bare_bytes = pair_bytes_of(bare);
		constexpr std::size_t kNodes = 64;
		Action* step = nullptr;
		Run nodes{[&](deluge::edits::Context& ctx) {
			project::DocAutoParam& lane = *ctx.model.resolve_param(kVolume, deluge::edits::recorder());
			lane.clip_offset += 1;
			project::ParamNodeVector& written = lane.write_nodes();
			written.clear();
			(void)written.reserveExtra(static_cast<int32_t>(kNodes));
		}};
		expect(in_new_step(*f.song, nodes, &step)).to_equal(Error::NONE);
		expect(pair_bytes_of(step)).to_be_greater_than(bare_bytes + (kNodes * sizeof(project::RelativeParamNode)) - 1);
		actionLogger.deleteAllLogs();
	});

	it("records a lane a gesture clears as one pair in its step, and undoes it", _ {
		spec::SongFixture f = spec::make_synth_song();
		const ViewUp view;
		actionLogger.deleteAllLogs();
		automate_volume(*f.song);
		const project::NodeStateId automated = f.song->project.read_param(kVolume)->node_state();
		Action* step = actionLogger.getNewAction(ActionType::AUTOMATION_DELETE, ActionAddition::NOT_ALLOWED);
		const std::optional<deluge::bridge::LaneTarget> lane = deluge::bridge::lane_exact(*f.song, kVolume);
		expect(std::pair{step != nullptr, lane.has_value()}).to_equal(std::pair{true, true});
		if (step == nullptr || !lane) {
			return;
		}
		deluge::automation::delete_automation(*lane, step, true);
		actionLogger.closeAction(ActionType::AUTOMATION_DELETE);
		expect(f.song->project.read_param(kVolume)->nodes().size()).to_equal(0UZ);
		expect(lane_pairs_in(step)).to_equal(1UZ);
		expect(undo()).to_equal(true);
		expect(f.song->project.read_param(kVolume)->node_state()).to_equal(automated);
		actionLogger.deleteAllLogs();
	});

	it("undoes a step whose clip value write came after its lane pair, the pair judged as the write's undo leaves it", _ {
		spec::SongFixture f = spec::make_synth_song();
		const ViewUp view;
		actionLogger.deleteAllLogs();
		automate_volume_kept(*f.song);
		actionLogger.deleteAllLogs();
		const int64_t before = volume_offset(*f.song);
		Action* step = nullptr;
		Run turn{[&](deluge::edits::Context& ctx) { ctx.model.resolve_param(kVolume, deluge::edits::recorder())->clip_offset = before + 1000; }};
		expect(in_new_step(*f.song, turn, &step)).to_equal(Error::NONE);
		expect(step).not_().to_be_null();
		if (step == nullptr) {
			return;
		}
		deluge::edits::Context ctx{*f.song, f.song->project};
		deluge::edits::SetClipValue value{kVolume, 0x20000000};
		expect(deluge::edits::apply(ctx, value)).to_equal(Error::NONE);
		const int64_t after = volume_offset(*f.song);
		expect(undo()).to_equal(true);
		expect(volume_offset(*f.song)).to_equal(before);
		expect(redo()).to_equal(true);
		expect(volume_offset(*f.song)).to_equal(after);
		actionLogger.deleteAllLogs();
	});

	it("undoes a step whose lane a shift moved after its clip value write, the write judged by the shift's undo", _ {
		spec::SongFixture f = spec::make_synth_song();
		const ViewUp view;
		actionLogger.deleteAllLogs();
		automate_volume_kept(*f.song);
		actionLogger.deleteAllLogs();
		const int64_t before = volume_offset(*f.song);
		const std::vector<int32_t> positions = node_positions(*f.song);
		Action* step = nullptr;
		Run turn{[&](deluge::edits::Context& ctx) { ctx.model.resolve_param(kVolume, deluge::edits::recorder())->clip_offset = before + 1000; }};
		expect(in_new_step(*f.song, turn, &step)).to_equal(Error::NONE);
		expect(step).not_().to_be_null();
		if (step == nullptr) {
			return;
		}
		deluge::edits::Context ctx{*f.song, f.song->project};
		deluge::edits::SetClipValue value{kVolume, 0x20000000};
		expect(deluge::edits::apply(ctx, value)).to_equal(Error::NONE);
		deluge::edits::ShiftLane shift{kVolume, 12, 96};
		expect(deluge::edits::apply(ctx, shift, step)).to_equal(Error::NONE);
		expect(node_positions(*f.song)).not_().to_equal(positions);
		expect(undo()).to_equal(true);
		expect(volume_offset(*f.song)).to_equal(before);
		expect(node_positions(*f.song)).to_equal(positions);
		actionLogger.deleteAllLogs();
	});

	it("undoes a step whose clip value writes merged around its lane pair, the pair following the later write", _ {
		spec::SongFixture f = spec::make_synth_song();
		const ViewUp view;
		actionLogger.deleteAllLogs();
		automate_volume_kept(*f.song);
		actionLogger.deleteAllLogs();
		const int64_t before = volume_offset(*f.song);
		deluge::edits::Context ctx{*f.song, f.song->project};
		Action* step = actionLogger.getNewAction(ActionType::NOTE_EDIT, ActionAddition::NOT_ALLOWED);
		expect(step).not_().to_be_null();
		if (step == nullptr) {
			return;
		}
		deluge::edits::SetClipValue first{kVolume, 0x10000000};
		expect(deluge::edits::apply(ctx, first)).to_equal(Error::NONE);
		Run turn{[&](deluge::edits::Context& c) { c.model.resolve_param(kVolume, deluge::edits::recorder())->clip_offset += 1000; }};
		expect(deluge::edits::apply(ctx, turn, step)).to_equal(Error::NONE);
		deluge::edits::SetClipValue second{kVolume, 0x20000000};
		expect(deluge::edits::apply(ctx, second)).to_equal(Error::NONE);
		actionLogger.closeAction(ActionType::NOTE_EDIT);
		const int64_t after = volume_offset(*f.song);
		expect(undo()).to_equal(true);
		expect(volume_offset(*f.song)).to_equal(before);
		expect(redo()).to_equal(true);
		expect(volume_offset(*f.song)).to_equal(after);
		actionLogger.deleteAllLogs();
	});

	it("keeps another lane's played value through a long run of clip value writes on one lane", _ {
		spec::SongFixture f = spec::make_synth_song();
		const ViewUp view;
		actionLogger.deleteAllLogs();
		const project::DocAutoParam* pan = f.song->project.read_param(kPan);
		expect(pan).not_().to_be_null();
		if (pan == nullptr) {
			return;
		}
		const project::DocAutoParam pan_before = *pan;
		Run turn{[&](deluge::edits::Context& ctx) { ctx.model.resolve_param(kPan, deluge::edits::recorder())->clip_offset += 0x01000000; }};
		expect(in_new_step(*f.song, turn)).to_equal(Error::NONE);
		expect(deluge::bridge::played_at(kPan, pan_before).has_value()).to_equal(true);
		deluge::edits::Context ctx{*f.song, f.song->project};
		for (int32_t tick = 1; tick <= 40; ++tick) {
			deluge::edits::SetClipValue value{kVolume, int64_t{tick} * 0x01000000};
			expect(deluge::edits::apply(
			           ctx, value,
			           deluge::edits::StepOpening{.type = ActionType::MISC, .addition = ActionAddition::ALLOWED}))
			    .to_equal(Error::NONE);
		}
		expect(deluge::bridge::played_at(kPan, pan_before).has_value()).to_equal(true);
		actionLogger.deleteAllLogs();
	});

	it("keeps the history on a clip value write no step holds", _ {
		spec::SongFixture f = spec::make_synth_song();
		const ViewUp view;
		actionLogger.deleteAllLogs();
		automate_volume_kept(*f.song);
		expect(actionLogger.history_broken()).to_equal(false);
		deluge::edits::Context ctx{*f.song, f.song->project};
		deluge::edits::SetClipValue value{kVolume, 0x20000000};
		expect(deluge::edits::apply_unheld(ctx, value)).to_equal(Error::NONE);
		expect(actionLogger.history_broken()).to_equal(false);
		actionLogger.deleteAllLogs();
	});

	it("undoes a lane write behind a clear of the lane once the clear is undone", _ {
		spec::SongFixture f = spec::make_synth_song();
		const ViewUp view;
		actionLogger.deleteAllLogs();
		const project::NodeStateId unautomated = f.song->project.read_param(kVolume)->node_state();
		automate_volume_kept(*f.song);
		const project::NodeStateId automated = f.song->project.read_param(kVolume)->node_state();
		deluge::edits::Context ctx{*f.song, f.song->project};
		expect(deluge::edits::delete_param_automation(ctx, kVolume)).to_equal(Error::NONE);
		actionLogger.closeAction(ActionType::AUTOMATION_DELETE);
		expect(undo()).to_equal(true);
		expect(f.song->project.read_param(kVolume)->node_state()).to_equal(automated);
		expect(undo()).to_equal(true);
		expect(f.song->project.read_param(kVolume)->node_state()).to_equal(unautomated);
		actionLogger.deleteAllLogs();
	});

	it("undoes a take's committed lane to the lane as its first commit found it", _ {
		spec::SongFixture f = spec::make_synth_song();
		const ViewUp view;
		actionLogger.deleteAllLogs();
		const int64_t before = volume_offset(*f.song);
		const std::optional<deluge::bridge::LaneTarget> lane = deluge::bridge::lane_exact(*f.song, kVolume);
		expect(lane.has_value()).to_equal(true);
		if (!lane) {
			return;
		}
		project::DocAutoParam* copy = deluge::modulation::makeWorkingCopy(*lane, 8).copy;
		expect(copy).not_().to_be_null();
		if (copy == nullptr) {
			return;
		}
		{
			deluge::memory::RenderBlock block; // the render writes the take into its copy
			copy->clip_offset = before + 4321;
			deluge::modulation::noteWorkingCopyWritten(*copy);
		}
		deluge::modulation::commitWorkingCopies();
		expect(volume_offset(*f.song)).to_equal(before + 4321);
		Action* const take = actionLogger.firstAction[BEFORE];
		expect(lane_pairs_in(take)).to_equal(1UZ);
		deluge::modulation::releaseWorkingCopies();
		actionLogger.closeAction(ActionType::RECORD);
		expect(undo()).to_equal(true);
		expect(volume_offset(*f.song)).to_equal(before);
		actionLogger.deleteAllLogs();
	});

	it("commits a take's lane into a step of the pass's own, not the older step before it", _ {
		spec::SongFixture f = spec::make_synth_song();
		const ViewUp view;
		actionLogger.deleteAllLogs();
		const int64_t pan = f.song->project.read_param(kPan)->clip_offset;
		Run turn{[&](deluge::edits::Context& ctx) { ctx.model.resolve_param(kPan, deluge::edits::recorder())->clip_offset = pan + 1000; }};
		Action* knob = nullptr;
		expect(in_new_step(*f.song, turn, &knob)).to_equal(Error::NONE);
		const int64_t before = volume_offset(*f.song);
		const std::optional<deluge::bridge::LaneTarget> lane = deluge::bridge::lane_exact(*f.song, kVolume);
		expect(lane.has_value()).to_equal(true);
		project::DocAutoParam* copy = lane ? deluge::modulation::makeWorkingCopy(*lane, 8).copy : nullptr;
		expect(copy).not_().to_be_null();
		if (copy == nullptr) {
			actionLogger.deleteAllLogs();
			return;
		}
		{
			deluge::memory::RenderBlock block; // the render writes the take into its copy
			copy->clip_offset = before + 4321;
			deluge::modulation::noteWorkingCopyWritten(*copy);
		}
		deluge::modulation::commitWorkingCopies();
		deluge::modulation::releaseWorkingCopies();
		actionLogger.closeAction(ActionType::RECORD);
		expect(std::pair{lane_pairs_in(knob), lane_pairs_in(actionLogger.firstAction[BEFORE])}).to_equal(std::pair{1UZ, 1UZ});
		expect(actionLogger.firstAction[BEFORE]).not_().to_equal(knob);
		expect(undo()).to_equal(true);
		expect(std::pair{volume_offset(*f.song), f.song->project.read_param(kPan)->clip_offset}).to_equal(std::pair{before, pan + 1000});
		actionLogger.deleteAllLogs();
	});
});
// clang-format on

DELUGE_SPEC(lane_pairs_spec, lane_pairs)
