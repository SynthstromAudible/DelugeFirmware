#include "plugin/types/param.h"
#include "project/doc_output.h"
#include "project/param_address.h"
#include "project/topology/ids.h"
#include "project/topology/topology.h"
#include "project/version_capture.h"

#include "model_hooks_for_tests.h"
#include "project/baselines.h"
#include "project/capture_stores.h"
#include "project/captured_versions.h"
#include "project/lane_write_scope.h"
#include "project/mapping_table.h"
#include "project/param_automation.h"
#include "project/record_store.h"
#include "project/shared.h"
#include "project/song.h"

#include <array>
#include <cstdint>
#include <string>
#include <utility>

#include <cppspec.hpp>

using deluge::plugin::ParamId;
using deluge::project::CapturedVersions;
using deluge::project::DocOutput;
using deluge::project::Instance;
using deluge::project::InstanceId;
using deluge::project::LaneWrite;
using deluge::project::LaneWriteScope;
using deluge::project::OwnerId;
using deluge::project::Track;
using deluge::project::TrackId;
using deluge::project::VersionCapture;

namespace {

constexpr uint32_t kOutput = 4;
constexpr ParamId kVolume{3};

/// @return A song holding the output kOutput named @p name, written outside any frame.
deluge::project::Song song_with_output(const std::string& name) {
	deluge::project::Song song;
	const LaneWriteScope scope{LaneWrite::Fresh};
	song.output_structure.write(kOutput)->identity.write().name = name;
	return song;
}

/// @brief Renames kOutput under @p kind.
void rename(deluge::project::Song& song, LaneWrite kind, const std::string& name) {
	const LaneWriteScope scope{kind};
	song.output_structure.write(kOutput)->identity.write().name = name;
}

/// A record of a store the spec declares, to capture through the store list.
struct TestRecord {
	int32_t value{0};
	bool operator==(const TestRecord&) const = default;
};

deluge::project::RecordStore<uint32_t, TestRecord> g_test_store;

/// The spec's store, declared to the capture as a song's stores are.
struct TestRecords {
	using Key = uint32_t;
	using Record = TestRecord;
	using Noted = deluge::project::RecordStore<uint32_t, TestRecord>::Noted;
	static deluge::project::Shared<TestRecord> live(const deluge::project::Song& /*song*/, const Key& key) {
		return g_test_store.version(key);
	}
	static void restore(deluge::project::Song& /*song*/, const Key& key, deluge::project::Shared<TestRecord> version,
	                    const Noted& /*by*/) {
		g_test_store.restore(key, std::move(version));
	}
	static Noted on_noted(deluge::project::Song& /*song*/, Noted noted) { return g_test_store.on_noted(noted); }
};

} // namespace

// clang-format off
describe version_capture("a capture frame noting the versions a recorded edit's writes replace", ${
	it("captures a store that declares itself", _ {
		deluge::project::Song song;
		{
			const LaneWriteScope seed{LaneWrite::Fresh};
			g_test_store.write(9)->value = 1;
		}
		using Stores = deluge::project::StoreList<deluge::project::OutputRecords, TestRecords>;
		deluge::project::BasicCapturedVersions<Stores> got;
		{
			deluge::project::BasicVersionCapture<Stores> frame{song};
			const LaneWriteScope edit{LaneWrite::Edit};
			g_test_store.write(9)->value = 2;
			got = frame.take();
		}
		expect(got.of<TestRecords>().size()).to_equal(1UZ);
		expect(std::pair{got.of<TestRecords>()[0].before->value, got.of<TestRecords>()[0].after->value})
		    .to_equal(std::pair{1, 2});
		expect(got.of<deluge::project::OutputRecords>().empty()).to_equal(true);
	});

	it("notes a drum's, the master chain's and the mapping table's version before a recorded write", _ {
		deluge::project::Song song;
		{
			const LaneWriteScope seed{LaneWrite::Fresh};
			song.drum_structure.write(5)->identity.write().name = "A";
		}
		CapturedVersions got;
		{
			VersionCapture frame{song};
			const LaneWriteScope edit{LaneWrite::Edit};
			song.drum_structure.write(5)->identity.write().name = "B";
			song.master_effects.write()->filter_type = 2;
			(void)song.mappings.learn(deluge::project::Mapping{});
			got = frame.take();
		}
		const auto& drums = got.of<deluge::project::DrumRecords>();
		expect(drums.size()).to_equal(1UZ);
		expect(std::pair{drums[0].before->identity->name, drums[0].after->identity->name})
		    .to_equal(std::pair{std::string{"A"}, std::string{"B"}});
		expect(std::pair{got.of<deluge::project::MasterChainRecord>().size(), got.of<deluge::project::MappingRecords>().size()})
		    .to_equal(std::pair{1UZ, 1UZ});
	});

	it("a clip mode write inside a frame is captured, and its restore puts the old version back", _ {
		deluge::project::Song song;
		{
			const LaneWriteScope seed{LaneWrite::Fresh};
			song.clip_modes.write(7)->in_scale_mode = true;
		}
		CapturedVersions got;
		{
			VersionCapture frame{song};
			const LaneWriteScope edit{LaneWrite::Edit};
			song.clip_modes.write(7)->in_scale_mode = false;
			got = frame.take();
		}
		const auto& modes = got.of<deluge::project::ClipModeRecords>();
		expect(modes.size()).to_equal(1UZ);
		expect(std::pair{modes[0].before->in_scale_mode, modes[0].after->in_scale_mode})
		    .to_equal(std::pair{true, false});
		{
			const LaneWriteScope undo{LaneWrite::Undo};
			deluge::project::ClipModeRecords::restore(song, 7, modes[0].before, deluge::project::Recorder::installed().sink<deluge::project::ClipModeRecords>(song));
		}
		expect(song.clip_modes.find(7)->in_scale_mode).to_be_true();
	});

	it("a versioned frame keeps a clip params pair", _ {
		deluge::project::Song song;
		{
			const LaneWriteScope seed{LaneWrite::Fresh};
			(void)song.clip_params.write(1);
		}
		CapturedVersions got;
		{
			VersionCapture frame{song};
			const LaneWriteScope edit{LaneWrite::Edit};
			song.clip_params.write(1).cables.push_back(deluge::project::DocCable{.depth = ParamId{7}, .polarity = 1});
			got = frame.take();
		}
		const auto& pairs = got.of<deluge::project::ClipParamRecords>();
		expect(pairs.size()).to_equal(1UZ);
		if (pairs.size() == 1) {
			expect(pairs[0].before->cables.size()).to_equal(0UZ);
			expect(pairs[0].after->cables.size()).to_equal(1UZ);
		}
	});

	it("a versioned frame keeps a backed params pair, made in the frame with no before", _ {
		deluge::project::Song song;
		CapturedVersions got;
		{
			VersionCapture frame{song};
			const LaneWriteScope edit{LaneWrite::Edit};
			(void)song.backed_params.write(OwnerId::instrument(2), 3);
			got = frame.take();
		}
		const auto& pairs = got.of<deluge::project::BackedParamRecords>();
		expect(pairs.size()).to_equal(1UZ);
		if (pairs.size() == 1) {
			expect(std::pair{static_cast<bool>(pairs[0].before), static_cast<bool>(pairs[0].after)})
			    .to_equal(std::pair{false, true});
		}
	});

	it("notes the version a record held before its first write in the frame", _ {
		deluge::project::Song song = song_with_output("was");
		const auto was = song.output_structure.version(kOutput);
		CapturedVersions got;
		{
			VersionCapture frame{song};
			rename(song, LaneWrite::Edit, "now");
			rename(song, LaneWrite::Edit, "later");
			got = frame.take();
		}
		expect(got.of<deluge::project::OutputRecords>().size()).to_equal(1UZ);
		expect(got.of<deluge::project::OutputRecords>()[0].before.get()).to_equal(was.get());
		expect(got.of<deluge::project::OutputRecords>()[0].after.get()).to_equal(song.output_structure.version(kOutput).get());
		expect(std::pair{got.of<deluge::project::OutputRecords>()[0].before->identity->name, got.of<deluge::project::OutputRecords>()[0].after->identity->name})
		    .to_equal(std::pair{std::string{"was"}, std::string{"later"}});
	});

	it("a captured write copies the record's part pointers and its one part", _ {
		deluge::project::Song song = song_with_output("was");
		CapturedVersions got;
		{
			VersionCapture frame{song};
			rename(song, LaneWrite::Edit, "now");
			got = frame.take();
		}
		const DocOutput& before = *got.of<deluge::project::OutputRecords>()[0].before;
		const DocOutput& after = *got.of<deluge::project::OutputRecords>()[0].after;
		expect(after.instrument.version().get()).to_equal(before.instrument.version().get());
		expect(after.identity.version().get()).not_().to_equal(before.identity.version().get());
	});

	it("notes nothing under Load, Fresh, Runtime, Unrecorded or Undo", _ {
		for (const LaneWrite kind : std::array{LaneWrite::Load, LaneWrite::Fresh, LaneWrite::Runtime,
		                                       LaneWrite::Unrecorded, LaneWrite::Undo}) {
			deluge::project::Song song = song_with_output("was");
			VersionCapture frame{song};
			rename(song, kind, "now");
			expect(std::pair{static_cast<int>(kind), frame.take().empty()})
			    .to_equal(std::pair{static_cast<int>(kind), true});
		}
	});

	it("notes a recording's commit", _ {
		deluge::project::Song song = song_with_output("was");
		VersionCapture frame{song};
		rename(song, LaneWrite::RecordingCommit, "now");
		expect(frame.take().of<deluge::project::OutputRecords>().size()).to_equal(1UZ);
	});

	it("notes nothing for a trial copy of the baselines", _ {
		deluge::project::Song song;
		VersionCapture frame{song};
		deluge::project::Song trial = song;
		{
			const LaneWriteScope scope{LaneWrite::Edit};
			deluge::project::set_baseline(trial, OwnerId::instrument(7), kVolume, 1, deluge::project::Recorder::installed());
		}
		expect(frame.take().empty()).to_be_true();
	});

	it("notes an owner's baselines replaced in the frame", _ {
		deluge::project::Song song;
		VersionCapture frame{song};
		{
			const LaneWriteScope scope{LaneWrite::Edit};
			deluge::project::set_baseline(song, OwnerId::instrument(7), kVolume, 1, deluge::project::Recorder::installed());
		}
		const CapturedVersions got = frame.take();
		expect(got.of<deluge::project::BaselineRecords>().size()).to_equal(1UZ);
		expect(std::pair{static_cast<bool>(got.of<deluge::project::BaselineRecords>()[0].before), got.of<deluge::project::BaselineRecords>()[0].after->params.size()})
		    .to_equal(std::pair{false, 1UZ});
	});

	it("the innermost frame takes the write", _ {
		deluge::project::Song song = song_with_output("was");
		VersionCapture outer{song};
		{
			VersionCapture inner{song};
			rename(song, LaneWrite::Edit, "now");
			expect(inner.take().of<deluge::project::OutputRecords>().size()).to_equal(1UZ);
		}
		expect(outer.take().empty()).to_be_true();
	});

	it("a shielding frame notes nothing and keeps its writes from the outer frame", _ {
		deluge::project::Song song = song_with_output("was");
		VersionCapture outer{song};
		{
			VersionCapture shield{song, VersionCapture::Keeps::Nothing};
			rename(song, LaneWrite::Edit, "now");
			expect(shield.take().empty()).to_be_true();
		}
		expect(outer.take().empty()).to_be_true();
	});

	it("notes a store's writes past a shield and a keep-nothing frame into the keeping frame outside them", _ {
		deluge::project::Song song = song_with_output("was");
		VersionCapture outer{song};
		{
			const deluge::project::ShieldedStores<deluge::project::OutputRecords> shield{song};
			VersionCapture keeps_nothing{song, VersionCapture::Keeps::Nothing};
			const deluge::project::NotedPastShields<deluge::project::OutputRecords> lifted{song};
			rename(song, LaneWrite::Edit, "now");
		}
		const CapturedVersions got = outer.take();
		expect(got.of<deluge::project::OutputRecords>().size()).to_equal(1UZ);
	});

	it("notes a store's writes as it would without the lift where no keeping frame is open", _ {
		deluge::project::Song song = song_with_output("was");
		{
			const deluge::project::NotedPastShields<deluge::project::OutputRecords> lifted{song};
			rename(song, LaneWrite::Edit, "now");
		}
		VersionCapture frame{song};
		{
			const deluge::project::NotedPastShields<deluge::project::OutputRecords> lifted{song};
			rename(song, LaneWrite::Edit, "again");
		}
		expect(frame.take().of<deluge::project::OutputRecords>().size()).to_equal(1UZ);
	});

	it("a record made in the frame has no before, a record erased has no after", _ {
		deluge::project::Song song = song_with_output("was");
		CapturedVersions got;
		{
			VersionCapture frame{song};
			const LaneWriteScope scope{LaneWrite::Edit};
			song.output_structure.write(kOutput + 1)->identity.write().name = "made";
			song.output_structure.remove(kOutput);
			got = frame.take();
		}
		expect(got.of<deluge::project::OutputRecords>().size()).to_equal(2UZ);
		for (const auto& pair : got.of<deluge::project::OutputRecords>()) {
			if (pair.key == kOutput) {
				expect(std::pair{static_cast<bool>(pair.before), static_cast<bool>(pair.after)})
				    .to_equal(std::pair{true, false});
			}
			else {
				expect(std::pair{static_cast<bool>(pair.before), static_cast<bool>(pair.after)})
				    .to_equal(std::pair{false, true});
			}
		}
	});

	it("a track added in the frame has no before", _ {
		deluge::project::Song song;
		CapturedVersions got;
		{
			VersionCapture frame{song};
			const LaneWriteScope scope{LaneWrite::Edit};
			(void)song.topology.add_track(Track{.id = TrackId{7}});
			song.topology.write_track(TrackId{7}).value()->instances.insert(Instance{.id = InstanceId{1}});
			got = frame.take();
		}
		expect(got.of<deluge::project::TrackRecords>().size()).to_equal(1UZ);
		expect(static_cast<bool>(got.of<deluge::project::TrackRecords>()[0].before)).to_equal(false);
		expect(got.of<deluge::project::TrackRecords>()[0].after->instances.size()).to_equal(1UZ);
	});

	it("captures the order and the track a remove writes", _ {
		deluge::project::Song song;
		for (const uint32_t id : {1U, 2U, 3U}) {
			(void)song.topology.add_track(Track{.id = TrackId{id}});
		}
		const auto two = song.topology.track_version(TrackId{2});
		const auto order = song.topology.order_version();
		CapturedVersions got;
		{
			VersionCapture frame{song};
			const LaneWriteScope scope{LaneWrite::Edit};
			song.topology.remove_track(TrackId{2});
			got = frame.take();
		}
		const auto& tracks = got.of<deluge::project::TrackRecords>();
		expect(tracks.size()).to_equal(1UZ);
		expect(tracks[0].before.get()).to_equal(two.get());
		expect(static_cast<bool>(tracks[0].after)).to_equal(false);
		const auto& orders = got.of<deluge::project::TrackOrderRecord>();
		expect(orders.size()).to_equal(1UZ);
		expect(orders[0].before.get()).to_equal(order.get());
		expect(orders[0].after->size()).to_equal(2UZ);
	});

	it("restores a track's version, and erases a track restored to none", _ {
		deluge::project::Song song;
		(void)song.topology.add_track(Track{.id = TrackId{7}});
		const auto held = song.topology.track_version(TrackId{7});
		song.topology.write_track(TrackId{7}).value()->instances.insert(Instance{.id = InstanceId{1}});
		song.topology.restore_track(TrackId{7}, held);
		expect(song.topology.track(TrackId{7})->instances.size()).to_equal(0UZ);
		song.topology.restore_track(TrackId{7}, {});
		expect(song.topology.track(TrackId{7})).to_be_null();
		song.topology.restore_track(TrackId{7}, held);
		expect(song.topology.track(TrackId{7})).not_().to_be_null();
	});
	it("restores a lane's nodes and clip offset as one compound edit", _ {
		deluge::project::Song song;
		song.master_params.engine_params[1].emplace();
		song.master_params.engine_params[1]->first = ParamId{90};
		song.master_params.engine_params[1]->params.resize(43);
		const deluge::project::ParamAddress volume{OwnerId::song(), deluge::project::ParamSpace::ENGINE, ParamId{129}};
		deluge::project::DocAutoParam lane;
		lane.clip_offset = 5;
		(void)lane.write_nodes().insertSorted(0);
		const int kernels = deluge::project::test::counts.kernels;
		const int lone = deluge::project::test::counts.lone_node_edits;
		deluge::project::ParamLaneRecords::restore(song, volume, deluge::project::Shared<deluge::project::DocAutoParam>::make(lane), {});
		expect(deluge::project::test::counts.kernels).to_equal(kernels + 1);
		expect(deluge::project::test::counts.lone_node_edits).to_equal(lone);
		expect(song.resolveParam(volume)->clip_offset).to_equal(int64_t{5});
	});

	it("reads a lane its owner does not hold as no version", _ {
		const deluge::project::Song song;
		const deluge::project::ParamAddress volume{OwnerId::song(), deluge::project::ParamSpace::ENGINE, ParamId{129}};
		expect(static_cast<bool>(deluge::project::ParamLaneRecords::live(song, volume))).to_equal(false);
	});

	it("restores a lane its owner cannot drop to no version as unautomated at offset 0", _ {
		deluge::project::Song song;
		song.master_params.engine_params[1].emplace();
		song.master_params.engine_params[1]->first = ParamId{90};
		song.master_params.engine_params[1]->params.resize(43);
		const deluge::project::ParamAddress volume{OwnerId::song(), deluge::project::ParamSpace::ENGINE, ParamId{129}};
		song.resolveParam(volume)->clip_offset = 7;
		deluge::project::ParamLaneRecords::restore(song, volume, {}, {});
		expect(song.resolveParam(volume)->clip_offset).to_equal(int64_t{0});
		expect(song.resolveParam(volume)->nodes().size()).to_equal(size_t{0});
	});
});
// clang-format on

CPPSPEC_SPEC(version_capture)
