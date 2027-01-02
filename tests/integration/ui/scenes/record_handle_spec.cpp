/// @file
/// @brief A recorded write finds its lane's working copy by the handle it was made with, never a later copy's.

#include "memory/heaps.h"
#include "model/baselines.h"
#include "model/clip/instrument_clip.h"
#include "model/edits/recording.h"
#include "model/note/row_publication.h"
#include "model/project_bridge/lane_target.h"
#include "model/project_bridge/param_ids.h"
#include "model/project_bridge/param_stack.h"
#include "model/song/song.h"
#include "modulation/automation/record_events.h"
#include "modulation/automation/working_copies.h"
#include "modulation/params/lane_publication.h"
#include "modulation/params/param.h"
#include "modulation/params/param_collection.h"
#include "playback/playback_handler.h"
#include "processing/players/player_commands.h"
#include "project/edit_guard.h"
#include "project/lane_write_scope.h"
#include "project/node_state.h"
#include "project/param_address.h"
#include "project/param_automation.h"
#include "project/param_node.h"
#include "project/while_recording.h"
#include "util/structural_edit_probe.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

#include "support/lane_values.h"
#include "support/song_fixture.h"

#include "cppspec.hpp"

import deluge.project.transaction;

namespace spec = deluge::ui::scenes::spec;
namespace params = deluge::modulation::params;
namespace bridge = deluge::bridge;
namespace wc = deluge::modulation;

namespace {

/// @brief The synth fixture's filter-frequency lane in its clip.
std::optional<bridge::LaneTarget> filter_lane(spec::SongFixture& f) {
	const deluge::project::ParamAddress address =
	    bridge::addressOf(deluge::project::OwnerId::instrument(*f.instrument->id()), params::Kind::Patched,
		                  params::LOCAL_LPF_FREQ, f.clip->id());
	return bridge::lane_exact(*f.song, address);
}

} // namespace

// clang-format off
describe record_handle("a working copy's handle", ${
	it("names its copy, and the same copy when made again", _ {
		spec::SongFixture f = spec::make_synth_song();
		spec::make_current(f.song);
		const std::optional<bridge::LaneTarget> lane = filter_lane(f);
		expect(lane.has_value()).to_be_true();
		if (lane) {
			const wc::WorkingCopy made = wc::makeWorkingCopy(*lane, wc::kNodesPerRecordedWrite);
			expect(made.copy).not_().to_be_null();
			expect(made.handle.generation).not_().to_equal(0u, "a made copy has a generation");
			expect(wc::copy_at(made.handle)).to_equal(made.copy);
			const wc::WorkingCopy again = wc::makeWorkingCopy(*lane, wc::kNodesPerRecordedWrite);
			expect(again.copy).to_equal(made.copy, "a second make finds it");
			expect(again.handle.generation).to_equal(made.handle.generation, "under the same handle");
			wc::releaseWorkingCopies();
			(void)wc::takeEndedSinceLastAsked(); // no later commit takes the release for a take's end
		}
		spec::make_current(nullptr);
	});

	it("keeps its lane's value when the lane's collection moves to another owner's baselines", _ {
		spec::SongFixture f = spec::make_synth_song();
		spec::make_current(f.song);
		const std::optional<bridge::LaneTarget> lane = filter_lane(f);
		expect(lane.has_value()).to_be_true();
		if (lane) {
			ParamCollection& collection = *lane->collection;
			const int32_t key = lane->param_id;
			{
				const deluge::project::LaneWriteScope seed{deluge::project::LaneWrite::Fresh}; // the spec's seed
				deluge::model::set_baseline(*f.song, deluge::project::OwnerId::instrument(*f.instrument->id()),
				                            bridge::paramIdOf(collection.getParamKind(), key), 0x10000000);
			}
			const int64_t before =
			    deluge::project::clip_value(collection.baselineOf(key), *collection.findDocParamForKey(key));
			const wc::WorkingCopy made = wc::makeWorkingCopy(*lane, wc::kNodesPerRecordedWrite);
			expect(made.copy).not_().to_be_null();
			if (made.copy != nullptr) {
				// A take's clip, made before its track names it, is framed by no owner until the topology names one
				collection.rebaseTo(nullptr, {});
				expect(deluge::project::clip_value(collection.baselineOf(key), *made.copy))
				    .to_equal(before, "the copy's value, read in its collection's new frame");
				expect(deluge::project::clip_value(collection.baselineOf(key), *collection.findDocParamForKey(key)))
				    .to_equal(before, "the model's value");
			}
			wc::releaseWorkingCopies();
			(void)wc::takeEndedSinceLastAsked(); // no later commit takes the release for a take's end
		}
		spec::make_current(nullptr);
	});

	it("a render-tier doc() is a counted fault that reads the unheld lane", _ {
		spec::SongFixture f = spec::make_synth_song();
		spec::make_current(f.song);
		const std::optional<bridge::LaneTarget> lane = filter_lane(f);
		expect(lane.has_value()).to_be_true();
		if (lane) {
			{
				const deluge::project::LaneWriteScope seed{deluge::project::LaneWrite::Fresh}; // the spec's seed
				(void)bridge::doc_of(*lane)->write_nodes().insertSorted(0);
			}
			const uint32_t reads = deluge::modulation::renderModelReads;
			std::size_t seen = 1;
			{
				const deluge::memory::RenderBlock block;
				seen = bridge::doc_of(*lane)->nodes().size();
			}
			expect(seen).to_equal(std::size_t{0});
			expect(deluge::modulation::renderModelReads - reads).to_equal(1u);
			deluge::modulation::renderModelReads = reads; // this leg's own fault
		}
		spec::make_current(nullptr);
	});

	it("commits every node the render wrote to its copy, the hand-over held", _ {
		spec::SongFixture f = spec::make_synth_song();
		spec::make_current(f.song);
		const std::optional<bridge::LaneTarget> lane = filter_lane(f);
		expect(lane.has_value()).to_be_true();
		if (lane) {
			const wc::WorkingCopy made = wc::makeWorkingCopy(*lane, wc::kNodesPerRecordedWrite);
			expect(made.copy).not_().to_be_null();
			if (made.copy != nullptr) {
				{
					// The render records into its copy
					const deluge::memory::RenderBlock block;
					const deluge::project::LaneWriteScope take{deluge::project::LaneWrite::RecordingCommit};
					for (const int32_t pos : {0, 96, 192}) {
						(void)made.copy->write_nodes().insertSorted(pos);
					}
					wc::noteWorkingCopyWritten(*made.copy);
				}
				const std::vector<deluge::project::ParamNode> recorded = deluge::test::resolved_nodes(*made.copy);
				const uint32_t held = deluge::heldStructuralEdits(deluge::StructuralContainer::LANE_NODES);
				wc::commitWorkingCopies();
				// The merge lands the copy with the render held off, so it reads no copy the render is writing
				expect(deluge::heldStructuralEdits(deluge::StructuralContainer::LANE_NODES)).to_be_greater_than(held);
				const deluge::project::DocAutoParam* model = bridge::doc_of(*lane);
				expect(model).not_().to_be_null();
				if (model != nullptr) {
					const std::vector<deluge::project::ParamNode> committed = deluge::test::resolved_nodes(*model);
					expect(committed.size()).to_equal(recorded.size());
					for (size_t i = 0; i < std::min(committed.size(), recorded.size()); i++) {
						expect(committed[i].pos).to_equal(recorded[i].pos);
						expect(committed[i].value).to_equal(recorded[i].value);
					}
				}
			}
			wc::releaseWorkingCopies();
			(void)wc::takeEndedSinceLastAsked(); // no later commit takes the release for a take's end
		}
		spec::make_current(nullptr);
	});

	it("plays the last published lane when an unheld edit runs out of memory", _ {
		spec::SongFixture f = spec::make_synth_song();
		spec::make_current(f.song);
		const std::optional<bridge::LaneTarget> lane = filter_lane(f);
		expect(lane.has_value()).to_be_true();
		if (lane) {
			ParamCollection& collection = *lane->collection;
			const int32_t key = lane->param_id;
			deluge::project::DocAutoParam* const doc = bridge::doc_of(*lane);
			{
				const deluge::project::LaneWriteScope seed{deluge::project::LaneWrite::Fresh}; // the spec's seed
				(void)doc->write_nodes().insertSorted(0);
			}
			expect(doc->nodes().size()).to_equal(std::size_t{1});
			expect(doc->nodes().capacity()).to_equal(std::size_t{1}, "full, so the next insert grows it");
			deluge::modulation::markLanesChanged(collection);
			deluge::modulation::publishDirtyLanes(true);
			f.song->live.rows.settle(*f.song); // the render takes the job's batch
			// The edit's growth fails inside its kernel, with the render live
			deluge::memory::failNextAllocationOfSize(2 * sizeof(deluge::project::RelativeParamNode));
			bool inserted = true;
			{
				const deluge::project::EditGuard kernel{deluge::project::ModelEdit::NodeKernel};
				const deluge::project::LaneWriteScope edit{deluge::project::LaneWrite::Unrecorded};
				inserted = doc->write_nodes().insertSorted(96).has_value();
			}
			expect(inserted).to_be_false();
			expect(deluge::memory::allocationFailurePending()).to_be_false();
			int32_t played = 0;
			{
				const deluge::memory::RenderBlock block;
				played = collection.playedLane(key).size();
			}
			expect(played).to_equal(1);
			// The next publish copies the whole lane
			{
				const deluge::project::LaneWriteScope edit{deluge::project::LaneWrite::Unrecorded};
				(void)doc->write_nodes().insertSorted(96);
			}
			deluge::modulation::markLanesChanged(collection);
			deluge::modulation::publishDirtyLanes(true);
			f.song->live.rows.settle(*f.song); // the render takes the job's batch
			{
				const deluge::memory::RenderBlock block;
				played = collection.playedLane(key).size();
			}
			expect(played).to_equal(2);
		}
		spec::make_current(nullptr);
	});

	it("a recorded lane keeps its value while Track Link turns its baseline mid-take", _ {
		spec::SongFixture f = spec::make_synth_song();
		spec::make_current(f.song);
		const std::optional<bridge::LaneTarget> lane = filter_lane(f);
		expect(lane.has_value()).to_be_true();
		if (lane) {
			ParamCollection& collection = *lane->collection;
			const int32_t key = lane->param_id;
			const deluge::project::OwnerId owner = deluge::project::OwnerId::instrument(*f.instrument->id());
			const auto param = bridge::paramIdOf(collection.getParamKind(), key);
			constexpr int32_t kBaseline = 0x10000000;
			constexpr int32_t kTurn = 0x01000000;
			{
				const deluge::project::LaneWriteScope seed{deluge::project::LaneWrite::Fresh}; // the spec's seed
				deluge::model::set_baseline(*f.song, owner, param, kBaseline);
			}
			deluge::modulation::markLanesChanged(collection);
			deluge::modulation::publishDirtyLanes(true);
			f.song->live.rows.settle(*f.song); // the render takes the job's batch
			const wc::WorkingCopy made = wc::makeWorkingCopy(*lane, wc::kNodesPerRecordedWrite);
			expect(made.copy).not_().to_be_null();
			int32_t before = 0;
			{
				const deluge::memory::RenderBlock block;
				before = collection.playedLane(key).base;
			}
			// The turn moves the track's baseline mid-take, published as a turn is
			{
				const deluge::project::LaneWriteScope seed{deluge::project::LaneWrite::Fresh}; // the turn, as seeded
				deluge::model::set_baseline(*f.song, owner, param, kBaseline + kTurn);
			}
			deluge::modulation::markLanesChanged(collection);
			deluge::modulation::publishDirtyLanes(true);
			f.song->live.rows.settle(*f.song); // the render takes the job's batch
			const uint32_t reads = deluge::modulation::renderUnpublishedReads;
			int32_t after = 0;
			{
				const deluge::memory::RenderBlock block;
				after = collection.playedLane(key).base;
			}
			expect(after).to_equal(before + kTurn);
			expect(deluge::modulation::renderUnpublishedReads - reads).to_equal(0u);
			wc::releaseWorkingCopies();
			(void)wc::takeEndedSinceLastAsked(); // no later commit takes the release for a take's end
		}
		spec::make_current(nullptr);
	});

	it("lands a value recorded before the lane's collection moves to another owner's baselines as recorded", _ {
		spec::SongFixture f = spec::make_synth_song();
		spec::make_current(f.song);
		const std::optional<bridge::LaneTarget> lane = filter_lane(f);
		expect(lane.has_value()).to_be_true();
		if (lane) {
			ParamCollection& collection = *lane->collection;
			{
				const deluge::project::LaneWriteScope seed{deluge::project::LaneWrite::Fresh}; // the spec's seed
				deluge::model::set_baseline(*f.song, deluge::project::OwnerId::instrument(*f.instrument->id()),
				                            bridge::paramIdOf(collection.getParamKind(), lane->param_id), 0x10000000);
			}
			const uint8_t savedState = playbackHandler.playbackState;
			const RecordingMode savedRecording = playbackHandler.recording;
			const bool savedActive = f.clip->activeIfNoSolo;
			const bool savedArmed = f.clip->armedForRecording;
			playbackHandler.playbackState = PLAYBACK_CLOCK_INTERNAL_ACTIVE;
			playbackHandler.recording = RecordingMode::NORMAL;
			f.clip->activeIfNoSolo = true;
			f.clip->armedForRecording = true;
			constexpr int32_t kValue = 500000000;
			const int32_t livePos = f.clip->loopLength() / 4;
			{
				const deluge::project::LaneWriteScope scope{deluge::project::LaneWrite::Edit}; // the knob turn, as its gesture scopes it
				deluge::project::Transaction transaction{f.song->project}; // as edits::apply holds an Edit's writes
				const deluge::edits::RecordInto recording{transaction};
				const deluge::edits::ParamStoresShield own_records{f.song->project}; // as edits::apply shields an Edit's
				lane->auto_param->setCurrentValueInResponseToUserInput(kValue, *lane, deluge::project::WhileRecording::Record, true, livePos, true, false);
			}
			// The write is still queued, in the frame it was made in, when the collection moves
			collection.rebaseTo(nullptr, {});
			wc::applyRecordEvents(*f.song);
			const wc::WorkingCopy copy = wc::find_working_copy(collection, lane->param_id);
			expect(copy.copy).not_().to_be_null();
			bool found = false;
			if (copy.copy != nullptr) {
				for (const auto& node :
				     deluge::test::resolved_nodes(*copy.copy, collection.baselineOf(lane->param_id))) {
					found = found || (node.pos == livePos && node.value == kValue);
				}
			}
			expect(found).to_be_true();
			playbackHandler.recording = RecordingMode::OFF;
			deluge::players::postPlayed(collection, lane->param_id,
			                            deluge::players::PlayerCommand::Kind::CANCEL_OVERRIDES, 0); // the write latched it
			wc::releaseWorkingCopies();
			(void)wc::takeEndedSinceLastAsked(); // no later commit takes the release for a take's end
			f.clip->activeIfNoSolo = savedActive;
			f.clip->armedForRecording = savedArmed;
			playbackHandler.recording = savedRecording;
			playbackHandler.playbackState = savedState;
		}
		spec::make_current(nullptr);
	});

	it("names nothing once its copy is released, and never the slot's next copy", _ {
		spec::SongFixture f = spec::make_synth_song();
		spec::make_current(f.song);
		const std::optional<bridge::LaneTarget> lane = filter_lane(f);
		expect(lane.has_value()).to_be_true();
		if (lane) {
			const wc::WorkingCopy first = wc::makeWorkingCopy(*lane, wc::kNodesPerRecordedWrite);
			expect(first.copy).not_().to_be_null();
			wc::releaseWorkingCopies();
			(void)wc::takeEndedSinceLastAsked(); // no later commit takes the release for a take's end
			expect(wc::copy_at(first.handle)).to_be_null();
			const wc::WorkingCopy second = wc::makeWorkingCopy(*lane, wc::kNodesPerRecordedWrite);
			expect(int(second.handle.index)).to_equal(int(first.handle.index), "the slot is reused");
			expect(wc::copy_at(first.handle)).to_be_null();
			expect(wc::copy_at(second.handle)).to_equal(second.copy);
			wc::releaseWorkingCopies();
			(void)wc::takeEndedSinceLastAsked(); // no later commit takes the release for a take's end
		}
		spec::make_current(nullptr);
	});

	it("carries a value recorded through the setter into its lane's copy", _ {
		spec::SongFixture f = spec::make_synth_song();
		spec::make_current(f.song);
		const std::optional<bridge::LaneTarget> lane = filter_lane(f);
		expect(lane.has_value()).to_be_true();
		if (lane) {
			const uint8_t savedState = playbackHandler.playbackState;
			const RecordingMode savedRecording = playbackHandler.recording;
			const bool savedActive = f.clip->activeIfNoSolo;
			const bool savedArmed = f.clip->armedForRecording;
			playbackHandler.playbackState = PLAYBACK_CLOCK_INTERNAL_ACTIVE;
			playbackHandler.recording = RecordingMode::NORMAL;
			f.clip->activeIfNoSolo = true;
			f.clip->armedForRecording = true;
			constexpr int32_t kValue = 500000000;
			const int32_t livePos = f.clip->loopLength() / 4;
			{
				const deluge::project::LaneWriteScope scope{deluge::project::LaneWrite::Edit}; // the knob turn, as its gesture scopes it
				deluge::project::Transaction transaction{f.song->project}; // as edits::apply holds an Edit's writes
				const deluge::edits::RecordInto recording{transaction};
				const deluge::edits::ParamStoresShield own_records{f.song->project}; // as edits::apply shields an Edit's
				lane->auto_param->setCurrentValueInResponseToUserInput(kValue, *lane, deluge::project::WhileRecording::Record, true, livePos, true, false);
			}
			wc::applyRecordEvents(*f.song);
			const wc::WorkingCopy copy = wc::find_working_copy(*lane->collection, lane->param_id);
			expect(copy.copy).not_().to_be_null();
			bool found = false;
			if (copy.copy != nullptr) {
				for (const auto& node : deluge::test::resolved_nodes(*copy.copy)) {
					found = found || (node.pos == livePos && node.value == kValue);
				}
			}
			expect(found).to_be_true();
			playbackHandler.recording = RecordingMode::OFF;
			deluge::players::postPlayed(*lane->collection, lane->param_id,
			                            deluge::players::PlayerCommand::Kind::CANCEL_OVERRIDES, 0); // the write latched it
			wc::releaseWorkingCopies();
			(void)wc::takeEndedSinceLastAsked(); // no later commit takes the release for a take's end
			f.clip->activeIfNoSolo = savedActive;
			f.clip->armedForRecording = savedArmed;
			playbackHandler.recording = savedRecording;
			playbackHandler.playbackState = savedState;
		}
		spec::make_current(nullptr);
	});

	it("drops a write queued for a released copy, leaving the slot's next copy as it was made", _ {
		spec::SongFixture f = spec::make_synth_song();
		spec::make_current(f.song);
		const std::optional<bridge::LaneTarget> lane = filter_lane(f);
		expect(lane.has_value()).to_be_true();
		if (lane) {
			const wc::WorkingCopy first = wc::makeWorkingCopy(*lane, wc::kNodesPerRecordedWrite);
			wc::releaseWorkingCopies();
			(void)wc::takeEndedSinceLastAsked();
			const wc::WorkingCopy second = wc::makeWorkingCopy(*lane, wc::kNodesPerRecordedWrite);
			expect(second.copy).not_().to_be_null();
			const size_t nodesBefore = second.copy != nullptr ? second.copy->nodes().size() : 0;
			const int32_t length = f.clip->loopLength();
			const wc::RecordEvent stale{.song = f.song,
			                            .copy = first.handle,
			                            .livePos = length / 4,
			                            .value = 500000000,
			                            .ticksToClear = 1,
			                            .effectiveLength = length,
			                            .posAtWhichPlaybackWillCut = 2147483647,
			                            .timePerInternalTick = 1};
			expect(wc::postRecordEvent(stale)).to_be_true();
			wc::applyRecordEvents(*f.song);
			if (second.copy != nullptr) {
				expect(second.copy->nodes().size()).to_equal(nodesBefore, "the later copy took no write");
			}
			wc::releaseWorkingCopies();
			(void)wc::takeEndedSinceLastAsked();
		}
		spec::make_current(nullptr);
	});

	it("leaves a committed copy the render writes without allocating, and the model as committed", _ {
		spec::SongFixture f = spec::make_synth_song();
		spec::make_current(f.song);
		const std::optional<bridge::LaneTarget> lane = filter_lane(f);
		expect(lane.has_value()).to_be_true();
		if (lane) {
			const wc::WorkingCopy made = wc::makeWorkingCopy(*lane, wc::kNodesPerRecordedWrite);
			expect(made.copy).not_().to_be_null();
			if (made.copy != nullptr) {
				{
					const deluge::project::LaneWriteScope scope{deluge::project::LaneWrite::Fresh}; // as the render records
					(void)made.copy->write_nodes().insertSorted(0);
				}
				wc::noteWorkingCopyWritten(*made.copy);
				wc::commitWorkingCopies();
				const deluge::project::DocAutoParam& model =
				    *lane->collection->findDocParamForKey(lane->param_id);
				const deluge::project::NodeStateId committed = model.node_state();
				const uint32_t allocations = deluge::memory::audioTierAllocations();
				{
					// As the render writes a latched lane's copy: the copy holds room of its own
					deluge::memory::RenderBlock block;
					(void)made.copy->write_nodes();
				}
				expect(deluge::memory::audioTierAllocations()).to_equal(allocations, "the render allocates nothing");
				expect(model.node_state()).to_equal(committed, "the model holds the version committed");
				expect(model.nodes().size()).to_equal(size_t{1});
			}
			wc::releaseWorkingCopies();
			(void)wc::takeEndedSinceLastAsked(); // no later commit takes the release for a take's end
		}
		spec::make_current(nullptr);
	});

	it("names nothing when it names no copy", _ {
		expect(wc::copy_at(wc::CopyHandle{})).to_be_null();
		expect(wc::copy_at(wc::CopyHandle{.index = 200, .generation = 1})).to_be_null();
	});
});
// clang-format on

CPPSPEC_SPEC(record_handle)
