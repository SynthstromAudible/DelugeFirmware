/// @file
/// @brief The host's `ArrangementEdits` on the arranged song: what each edit makes of the arrangement, its undo step,
///        and each refusal.

#include "support/arranger_rig.h"

#include "gui/ui/shell_host/shell_host.h"
#include "gui/ui/ui.h"
#include "gui/views/arranger_view.h"
#include "model/action/action_logger.h"
#include "model/clip/clip.h"
#include "model/project_bridge/lane_target.h"
#include "model/project_bridge/param_ids.h"
#include "model/project_bridge/param_stack.h"
#include "model/song/song.h"
#include "modulation/params/param.h"
#include "project/lane_write_scope.h"
#include "project/param_address.h"
#include "project/param_edit.h"
#include "ui/scenes/bind/ports/arrangement_edits.h"
#include "ui/scenes/bind/ports/transport_actions.h"

#include "cppspec.hpp"

#include <algorithm>
#include <initializer_list>
#include <optional>
#include <tuple>
#include <utility>
#include <vector>

#include "support/spec_main.h"

namespace ar = deluge::ui::test::arranger;
using deluge::ui::scenes::bind::EditRefusal;
using deluge::ui::scenes::bind::InstancePlace;

namespace {

/// @brief The arranged song with the arranger as the root, where its gestures run: an undo step opens only on a
///        root view. The rig takes the UIs down when it goes.
struct ArrangerRig {
	ar::Rig rig{ar::SongKind::ARRANGED};
	ArrangerRig() { setRootUILowLevel(&arrangerView); }
	ArrangerRig(const ArrangerRig&) = delete;
	ArrangerRig& operator=(const ArrangerRig&) = delete;
};

/// @brief The refusal @p r holds, or -1 for none.
template <typename T>
int refusal_of(const std::expected<T, EditRefusal>& r) {
	return r ? -1 : static_cast<int>(r.error());
}

/// @brief The song volume's lane, its automated flag raised as a write raises it; none where the song has none.
std::optional<deluge::bridge::LaneTarget> song_volume() {
	const deluge::project::ParamAddress volume{
	    .owner = deluge::project::OwnerId::song(),
	    .space = deluge::project::ParamSpace::ENGINE,
	    .id = deluge::bridge::paramIdOf(deluge::modulation::params::Kind::UnpatchedGlobal,
	                                    deluge::modulation::params::UNPATCHED_VOLUME)};
	return deluge::bridge::lane_exact(*currentSong, volume);
}

/// @brief One node a leg gives a lane: its position, value and whether it ramps into it.
struct NodeAt {
	int32_t pos;
	int32_t value;
	bool ramp;
};

/// @brief Gives the song volume's lane @p nodes, flagged automated as a write flags it, outside any step.
void set_nodes(const deluge::bridge::LaneTarget& lane, std::initializer_list<NodeAt> nodes) {
	deluge::project::DocAutoParam& doc = *deluge::bridge::doc_of(lane);
	const deluge::project::LaneFrame frame = deluge::bridge::frame_of(lane);
	{
		const deluge::project::LaneWriteScope scope{deluge::project::LaneWrite::Fresh};
		for (const NodeAt& node : nodes) {
			(void)deluge::project::setNodeAtPos(frame, doc, node.pos, node.value, node.ramp);
		}
	}
	lane.collection->notifyParamModifiedInSomeWay(
	    lane, {.automation_changed = true, .automated_before = false, .automated_now = true});
}

/// @brief @p lane's nodes, each its position, offset and whether it ramps, flattened, and its clip offset last.
std::vector<int64_t> nodes_of(const deluge::bridge::LaneTarget& lane) {
	const deluge::project::DocAutoParam& doc = *deluge::bridge::doc_of(lane);
	std::vector<int64_t> out;
	for (const deluge::project::RelativeParamNode& node : doc.nodes()) {
		out.insert(out.end(), {node.pos, node.offset(), node.interpolated() ? 1 : 0});
	}
	out.push_back(doc.clip_offset);
	return out;
}

bool undo() {
	return actionLogger.revert(BEFORE, false, false);
}

bool redo() {
	return actionLogger.revert(AFTER, false, false);
}

} // namespace

// clang-format off
describe arrangement_edits("scenes/arranger the host's ArrangementEdits", $ {
	it("adds an instance on empty time, cut short of the next, in one undo step", _ {
		ArrangerRig rig;
		auto& edits = deluge::gui::shell_host::arrangement_edits();
		const int32_t depth = ar::undo_depth();
		const auto made = edits.add_instance(InstancePlace{.track = ar::track(0), .pos = 6 * ar::bar()},
		                                     ar::session_clip(0), 4 * ar::bar());
		expect(refusal_of(made)).to_equal(-1);
		const auto after = ar::instances(0);
		expect(after.size()).to_equal(size_t{4});
		expect(after[1].pos).to_equal(6 * ar::bar());
		expect(after[1].length).to_equal(2 * ar::bar()); // the arrangement-only instance starts at bar 8
		expect(std::to_underlying(after[1].id)).to_equal(std::to_underlying(*made));
		expect(ar::undo_depth()).to_equal(depth + 1);
	});

	it("removes the last instance of an arrangement-only clip, and the clip with it", _ {
		ArrangerRig rig;
		const auto only = ar::instances(0)[1];
		const uint32_t clip_id = only.clip->id();
		const int32_t depth = ar::undo_depth();
		expect(refusal_of(deluge::gui::shell_host::arrangement_edits().remove_instance(ar::track(0), only.id)))
		    .to_equal(-1);
		expect(ar::undo_depth()).to_equal(depth + 1);
		expect(currentSong->clipForId(clip_id)).to_be_null();
		expect(ar::instances(0).size()).to_equal(size_t{2});
	});

	it("shortens an instance, and lengthens it only as far as the next", _ {
		ArrangerRig rig;
		auto& edits = deluge::gui::shell_host::arrangement_edits();
		const auto first = ar::instances(0)[0];
		expect(refusal_of(edits.resize_instance(ar::track(0), first.id, ar::bar()))).to_equal(-1);
		expect(ar::instances(0)[0].length).to_equal(ar::bar());
		expect(refusal_of(edits.resize_instance(ar::track(0), first.id, 20 * ar::bar()))).to_equal(-1);
		expect(ar::instances(0)[0].length).to_equal(8 * ar::bar()); // the arrangement-only instance starts at bar 8
	});

	it("moves an instance between the audio tracks and refuses an overlap or a synth track", _ {
		ArrangerRig rig;
		auto& edits = deluge::gui::shell_host::arrangement_edits();
		const auto audio = ar::instances(4)[0];
		// An audio track whose session clip is active takes no instance: the second track's is stopped first
		for (Clip* clip : currentSong->live.clips.session_clips) {
			if (clip->output == currentSong->getOutputFromIndex(5)) {
				clip->activeIfNoSolo = false;
			}
		}
		expect(refusal_of(edits.move_instance(ar::track(4), audio.id, {.track = ar::track(5), .pos = 2 * ar::bar()})))
		    .to_equal(-1);
		expect(ar::instances(5).size()).to_equal(size_t{1});
		for (const auto& moved : ar::instances(5)) {
			expect(std::to_underlying(moved.id)).to_equal(std::to_underlying(audio.id)); // the id travels with it
		}
		expect(refusal_of(edits.move_instance(ar::track(5), audio.id, {.track = ar::track(0), .pos = 0})))
		    .to_equal(static_cast<int>(EditRefusal::NotAudio));
		const auto synth = ar::instances(0)[2];
		expect(refusal_of(edits.move_instance(ar::track(0), synth.id, {.track = ar::track(0), .pos = ar::bar()})))
		    .to_equal(static_cast<int>(EditRefusal::Overlaps));
		expect(ar::instances(0)[2].pos).to_equal(12 * ar::bar());
	});

	it("points an instance at a session clip with that clip's length, and at none keeping its length", _ {
		ArrangerRig rig;
		auto& edits = deluge::gui::shell_host::arrangement_edits();
		const auto empty = ar::instances(0)[2];
		const int32_t depth = ar::undo_depth();
		expect(refusal_of(edits.set_instance_clip(ar::track(0), empty.id, ar::session_clip(0)))).to_equal(-1);
		expect(ar::undo_depth()).to_equal(depth + 1);
		expect(ar::instances(0)[2].clip).to_equal(currentSong->live.clips.session_clips[0]);
		expect(ar::instances(0)[2].length).to_equal(currentSong->live.clips.session_clips[0]->loopLength());
		const auto first = ar::instances(0)[0];
		expect(refusal_of(edits.set_instance_clip(ar::track(0), first.id, std::nullopt))).to_equal(-1);
		expect(ar::undo_depth()).to_equal(depth + 1); // the held instance's step, joined
		expect(ar::instances(0)[0].clip).to_be_null();
		expect(ar::instances(0)[0].length).to_equal(first.length);
	});

	it("empties an instance and sets the length the hold asks for in one step, which one undo takes back", _ {
		ArrangerRig rig;
		auto& edits = deluge::gui::shell_host::arrangement_edits();
		const auto first = ar::instances(0)[0];
		const int32_t depth = ar::undo_depth();
		expect(refusal_of(edits.set_instance_clip(ar::track(0), first.id, std::nullopt))).to_equal(-1);
		expect(refusal_of(edits.resize_instance(ar::track(0), first.id, 3 * ar::bar()))).to_equal(-1);
		expect(ar::undo_depth()).to_equal(depth + 1);
		expect(ar::instances(0)[0].clip).to_be_null();
		expect(ar::instances(0)[0].length).to_equal(3 * ar::bar());
		deluge::gui::shell_host::transport_actions().undo(false);
		expect(ar::instances(0)[0].clip).to_equal(first.clip);
		expect(ar::instances(0)[0].length).to_equal(first.length);
	});

	it("gives an empty instance its own clip, and makes another instance's clip unique", _ {
		ArrangerRig rig;
		auto& edits = deluge::gui::shell_host::arrangement_edits();
		const auto empty = ar::instances(0)[2];
		const auto given = edits.give_clip(ar::track(0), empty.id);
		expect(refusal_of(given)).to_equal(-1);
		expect(ar::instances(0)[2].clip).not_().to_be_null();
		expect(ar::instances(0)[2].clip->isArrangementOnlyClip()).to_be_true();
		expect(ar::instances(0)[2].clip->id()).to_equal(static_cast<uint32_t>(*given));
		const auto first = ar::instances(0)[0];
		const auto white = edits.clone_to_white(ar::track(0), first.id);
		expect(refusal_of(white)).to_equal(-1);
		expect(ar::instances(0)[0].clip->id()).to_equal(static_cast<uint32_t>(*white));
		expect(ar::instances(0)[0].clip->isArrangementOnlyClip()).to_be_true();
	});

	it("moves an arrangement-only clip into the session, and refuses an empty instance", _ {
		ArrangerRig rig;
		auto& edits = deluge::gui::shell_host::arrangement_edits();
		const auto only = ar::instances(0)[1];
		const auto moved = edits.move_to_session(ar::track(0), only.id, 0);
		expect(refusal_of(moved)).to_equal(-1);
		expect(moved->clip_id).to_equal(only.clip->id());
		expect(only.clip->isArrangementOnlyClip()).to_be_false();
		expect(currentSong->live.clips.session_clips.getIndexForClip(only.clip)).not_().to_equal(-1);
		const auto empty = ar::instances(0)[2];
		expect(refusal_of(edits.move_to_session(ar::track(0), empty.id, 0)))
		    .to_equal(static_cast<int>(EditRefusal::NothingThere));
	});

	it("inserts time after a position on every track, as one undo step", _ {
		ArrangerRig rig;
		const int32_t depth = ar::undo_depth();
		expect(refusal_of(deluge::gui::shell_host::arrangement_edits().shift_time(4 * ar::bar(), ar::bar())))
		    .to_equal(-1);
		expect(ar::instances(0)[1].pos).to_equal(9 * ar::bar());
		expect(ar::instances(0)[0].pos).to_equal(0);
		expect(ar::undo_depth()).to_equal(depth + 1);
	});

	it("undoing inserted time moves the song's automation back, a fade it stretched playing as before (#5425)", _ {
		ArrangerRig rig;
		const std::optional<deluge::bridge::LaneTarget> lane = song_volume();
		expect(lane.has_value()).to_be_true();
		if (!lane) {
			return;
		}
		deluge::project::DocAutoParam& doc = *deluge::bridge::doc_of(*lane);
		const deluge::project::LaneFrame frame = deluge::bridge::frame_of(*lane);
		{
			const deluge::project::LaneWriteScope scope{deluge::project::LaneWrite::Load}; // the song's seed: no step holds it
			(void)deluge::project::setNodeAtPos(frame, doc, 0, 0, false);
			(void)deluge::project::setNodeAtPos(frame, doc, 72, 7200, true);
		}
		lane->collection->notifyParamModifiedInSomeWay(
		    *lane, {.automation_changed = true, .automated_before = false, .automated_now = true});
		expect(refusal_of(deluge::gui::shell_host::arrangement_edits().shift_time(24, 24))).to_equal(-1);
		deluge::gui::shell_host::transport_actions().undo(false);
		std::vector<int32_t> wrong;
		for (int32_t tick = 0; tick <= 72; ++tick) {
			if (deluge::project::getValueAtPos(frame, doc, tick, 2147483647) != tick * 100) {
				wrong.push_back(tick);
			}
		}
		expect(std::pair{doc.nodes().size(), wrong}).to_equal(std::pair{std::size_t{2}, std::vector<int32_t>{}});
	});

	it("deletes time, the instances it would move before the position removed", _ {
		ArrangerRig rig;
		expect(refusal_of(deluge::gui::shell_host::arrangement_edits().shift_time(8 * ar::bar(), -4 * ar::bar())))
		    .to_equal(-1);
		const auto after = ar::instances(0);
		expect(after.size()).to_equal(size_t{2});
		expect(after[1].pos).to_equal(8 * ar::bar()); // bar 12's instance
	});

	it("refuses to remove an instance its track's record does not hold, opening no undo step", _ {
		ArrangerRig rig;
		const auto only = ar::instances(0)[1];
		// The record loses the instance while the published track table still lists it: the removal has nothing to
		// remove.
		deluge::project::Topology& topology = currentSong->project.topology;
		expect(std::ranges::count(topology.tracks(), ar::track(0), &deluge::project::Track::id)).to_equal(std::ptrdiff_t{1});
		const deluge::project::LaneWriteScope seed1{deluge::project::LaneWrite::Fresh}; // the spec's seed
		std::optional<deluge::project::RecordWriter<deluge::project::Track>> writer = topology.write_track(ar::track(0));
		deluge::project::Track* record = writer ? &**writer : nullptr;
		if (record == nullptr) {
			return;
		}
		const auto at = std::ranges::find(record->instances, only.id, &deluge::project::Instance::id);
		const deluge::project::Instance kept = *at;
		const auto index = at - record->instances.begin();
		record->instances.erase(at);
		const int32_t depth = ar::undo_depth();
		expect(refusal_of(deluge::gui::shell_host::arrangement_edits().remove_instance(ar::track(0), only.id)))
		    .to_equal(static_cast<int>(EditRefusal::NothingThere));
		expect(ar::undo_depth()).to_equal(depth);
		(void)record->instances.insert(record->instances.begin() + index, kept);
		expect(refusal_of(deluge::gui::shell_host::arrangement_edits().remove_instance(ar::track(0), deluge::project::InstanceId{0xFFFFFF})))
		    .to_equal(static_cast<int>(EditRefusal::NothingThere));
		expect(ar::undo_depth()).to_equal(depth);
	});

	it("refuses an insert that would carry the arrangement past its limit, changing nothing", _ {
		ArrangerRig rig;
		const int32_t depth = ar::undo_depth();
		// The arrangement ends at bar 13: room for an insert up to the limit less that
		expect(refusal_of(deluge::gui::shell_host::arrangement_edits().shift_time(0, kMaxSequenceLength)))
		    .to_equal(static_cast<int>(EditRefusal::BreachesMaxLength));
		expect(ar::instances(0)[1].pos).to_equal(8 * ar::bar());
		expect(ar::undo_depth()).to_equal(depth);
		expect(refusal_of(
		           deluge::gui::shell_host::arrangement_edits().shift_time(0, kMaxSequenceLength - 13 * ar::bar())))
		    .to_equal(-1);
	});

	it("clears the arrangement, and one undo brings every instance back under its id", _ {
		ArrangerRig rig;
		const auto before = ar::instances(0);
		deluge::gui::shell_host::arrangement_edits().clear_arrangement();
		expect(ar::instances(0).empty()).to_be_true();
		deluge::gui::shell_host::transport_actions().undo(false);
		const auto back = ar::instances(0);
		expect(back.size()).to_equal(before.size());
		expect(std::to_underlying(back[1].id)).to_equal(std::to_underlying(before[1].id));
	});
	it("inserting arranger time undoes the song's lanes exactly", _ {
		ArrangerRig rig;
		const std::optional<deluge::bridge::LaneTarget> lane = song_volume();
		expect(lane.has_value()).to_equal(true);
		if (!lane) {
			return;
		}
		set_nodes(*lane, {{0, 0, false}, {4 * ar::bar(), 1 << 28, true}, {6 * ar::bar(), 1 << 26, false},
		                  {10 * ar::bar(), 3 << 27, true}});
		const std::vector<int64_t> before = nodes_of(*lane);
		expect(refusal_of(deluge::gui::shell_host::arrangement_edits().shift_time(3 * ar::bar(), ar::bar())))
		    .to_equal(-1);
		const std::vector<int64_t> after = nodes_of(*lane);
		expect(after).not_().to_equal(before);
		expect(undo()).to_equal(true);
		expect(nodes_of(*lane)).to_equal(before);
		expect(redo()).to_equal(true);
		expect(nodes_of(*lane)).to_equal(after);
	});

	it("deleting arranger time over ramps and holds undoes exactly", _ {
		ArrangerRig rig;
		const std::optional<deluge::bridge::LaneTarget> lane = song_volume();
		expect(lane.has_value()).to_equal(true);
		if (!lane) {
			return;
		}
		set_nodes(*lane, {{0, 0, false}, {4 * ar::bar(), 1 << 28, true}, {6 * ar::bar(), 1 << 26, false},
		                  {10 * ar::bar(), 3 << 27, true}});
		const std::vector<int64_t> before = nodes_of(*lane);
		// Through the ramp to the node at its far edge, then through the ramp short of it
		for (const int32_t bars : {2, 1}) {
			expect(refusal_of(
			           deluge::gui::shell_host::arrangement_edits().shift_time(2 * ar::bar(), -bars * ar::bar())))
			    .to_equal(-1);
			const std::vector<int64_t> after = nodes_of(*lane);
			expect(after).not_().to_equal(before);
			expect(undo()).to_equal(true);
			expect(nodes_of(*lane)).to_equal(before);
			expect(redo()).to_equal(true);
			expect(nodes_of(*lane)).to_equal(after);
			expect(undo()).to_equal(true);
		}
	});

	it("refuses the undo of an arranger time edit whose song lane changed behind its record, and leaves the lane", _ {
		ArrangerRig rig;
		const std::optional<deluge::bridge::LaneTarget> lane = song_volume();
		expect(lane.has_value()).to_equal(true);
		if (!lane) {
			return;
		}
		set_nodes(*lane, {{0, 0, false}, {4 * ar::bar(), 1 << 28, true}});
		for (const int32_t amount : {ar::bar(), -ar::bar()}) {
			expect(refusal_of(deluge::gui::shell_host::arrangement_edits().shift_time(2 * ar::bar(), amount)))
			    .to_equal(-1);
			{
				// A write the history holds no record of, as a slip would make it
				const deluge::project::LaneWriteScope scope{deluge::project::LaneWrite::Edit};
				std::ignore = deluge::bridge::doc_of(*lane)->write_nodes().insertSorted(amount > 0 ? 7 : 9);
			}
			const std::vector<int64_t> changed = nodes_of(*lane);
			expect(undo()).to_equal(false);
			expect(nodes_of(*lane)).to_equal(changed);
			actionLogger.deleteAllLogs();
		}
	});
});
// clang-format on

DELUGE_SPEC(arrangement_edits_spec, arrangement_edits)
