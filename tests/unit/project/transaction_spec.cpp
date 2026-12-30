#include "plugin/types/param.h"
#include "project/baselines.h"
#include "project/capture_stores.h"
#include "project/captured_versions.h"
#include "project/doc_clip.h"
#include "project/doc_note_row.h"
#include "project/doc_output.h"
#include "project/lane_write_scope.h"
#include "project/mapping_table.h"
#include "project/param_address.h"
#include "project/param_automation.h"
#include "project/recorder.h"
#include "project/shared.h"
#include "project/song.h"
#include "project/topology/ids.h"
#include "project/topology/topology.h"
#include "project/unrecorded.h"

#include "model_hooks_for_tests.h"

#include <cppspec.hpp>

import std;
import deluge.project.transaction;

using deluge::plugin::ParamId;
using deluge::project::BackedParamRecords;
using deluge::project::BaselineRecords;
using deluge::project::CapturedVersions;
using deluge::project::ClipFieldRecords;
using deluge::project::ClipModeRecords;
using deluge::project::ClipParamRecords;
using deluge::project::DocClip;
using deluge::project::DocNoteRow;
using deluge::project::DocOutput;
using deluge::project::DrumRecords;
using deluge::project::Instance;
using deluge::project::InstanceId;
using deluge::project::kUnrecorded;
using deluge::project::LaneWrite;
using deluge::project::LaneWriteScope;
using deluge::project::MappingRecords;
using deluge::project::MasterChainRecord;
using deluge::project::NoteRowRecords;
using deluge::project::OutputRecords;
using deluge::project::OwnerId;
using deluge::project::ParamAddress;
using deluge::project::ParamLaneRecords;
using deluge::project::Recorder;
using deluge::project::SongSettingsRecord;
using deluge::project::StoreSet;
using deluge::project::Track;
using deluge::project::TrackId;
using deluge::project::TrackOrderRecord;
using deluge::project::TrackRecords;
using deluge::project::Transaction;

namespace {

constexpr uint32_t kOutput = 1;
constexpr uint32_t kClip = 7;
constexpr deluge::project::NoteRowId kRow{3};
constexpr ParamId kVolume{3};

/// @return A song holding the output kOutput named "a", written outside any transaction.
deluge::project::Song song_with_output() {
	deluge::project::Song song;
	const LaneWriteScope fresh{LaneWrite::Fresh};
	song.output_structure.write(kOutput, kUnrecorded)->identity.write().name = "a";
	return song;
}

/// @brief Names kOutput @p name in @p song, noted by @p by.
void rename(deluge::project::Song& song, const OutputRecords::Noted& by, const std::string& name) {
	song.output_structure.write(kOutput, by)->identity.write().name = name;
}

/// @return The song master's volume lane, made in @p song's params.
ParamAddress master_volume(deluge::project::Song& song) {
	song.master_params.engine_params[1].emplace();
	song.master_params.engine_params[1]->first = ParamId{90};
	song.master_params.engine_params[1]->params.resize(43);
	return ParamAddress{OwnerId::song(), deluge::project::ParamSpace::ENGINE, ParamId{129}};
}

/// @return The row kRow of the clip kClip, made in @p song outside any transaction.
DocNoteRow& clip_row(deluge::project::Song& song) {
	const LaneWriteScope fresh{LaneWrite::Fresh};
	DocClip& clip = song.getOrCreateDocClip({.clip_id = kClip});
	DocNoteRow& row = clip.note_rows.emplace_back();
	row.row_id = kRow;
	row.clip = deluge::project::ClipId{kClip};
	return row;
}

} // namespace

// clang-format off
describe transaction("a transaction noting the versions a write replaces", ${
	it("notes a record's first version and its latest", _ {
		deluge::project::Song song = song_with_output();
		Transaction tx{song};
		const LaneWriteScope edit{LaneWrite::Edit};
		rename(song, Recorder{tx}.sink<OutputRecords>(song), "b");
		rename(song, Recorder{tx}.sink<OutputRecords>(song), "c");
		const CapturedVersions got = tx.pairs();
		expect(got.of<OutputRecords>().size()).to_equal(1UZ);
		expect(std::pair{got.of<OutputRecords>()[0].before->identity->name, got.of<OutputRecords>()[0].after->identity->name})
		    .to_equal(std::pair{std::string{"a"}, std::string{"c"}});
	});

	it("leaves out an output written back to its first version", _ {
		deluge::project::Song song = song_with_output();
		Transaction tx{song};
		const LaneWriteScope edit{LaneWrite::Edit};
		rename(song, Recorder{tx}.sink<OutputRecords>(song), "b");
		rename(song, Recorder{tx}.sink<OutputRecords>(song), "a");
		expect(tx.empty()).to_be_true();
	});

	it("leaves out a note row noted and left as it was", _ {
		deluge::project::Song song;
		const DocNoteRow& row = clip_row(song);
		Transaction tx{song};
		const LaneWriteScope edit{LaneWrite::Edit};
		song.note_row(row, tx);
		expect(tx.empty()).to_be_true();
	});

	it("leaves out a lane noted and left as it was", _ {
		deluge::project::Song song;
		const ParamAddress volume = master_volume(song);
		Transaction tx{song};
		const LaneWriteScope edit{LaneWrite::Edit};
		(void)song.resolve_param(volume, tx);
		expect(tx.empty()).to_be_true();
	});

	it("notes nothing of an unrecorded write", _ {
		deluge::project::Song song = song_with_output();
		Transaction tx{song};
		const LaneWriteScope edit{LaneWrite::Edit};
		rename(song, kUnrecorded, "b");
		expect(tx.empty()).to_be_true();
	});

	it("counts an unrecorded write under an edit as an unheld edit", _ {
		deluge::project::Song song = song_with_output();
		deluge::project::reset_unheld_record_edits();
		const LaneWriteScope edit{LaneWrite::Edit};
		rename(song, kUnrecorded, "b");
		expect(deluge::project::unheld_record_edits()).to_equal(1U);
	});

	it("keeps a write's note whatever lane-write scope is open", _ {
		deluge::project::Song song = song_with_output();
		Transaction tx{song};
		const LaneWriteScope load{LaneWrite::Load};
		rename(song, Recorder{tx}.sink<OutputRecords>(song), "b");
		expect(tx.pairs().of<OutputRecords>().size()).to_equal(1UZ);
	});

	it("notes nothing of a write to a copy of the model", _ {
		deluge::project::Song song = song_with_output();
		Transaction tx{song};
		deluge::project::Song trial = song;
		const LaneWriteScope edit{LaneWrite::Edit};
		rename(trial, Recorder{tx}.sink<OutputRecords>(trial), "b");
		expect(tx.empty()).to_be_true();
	});

	it("counts a write to a copy of the model under an edit as an unheld edit", _ {
		deluge::project::Song song = song_with_output();
		Transaction tx{song};
		deluge::project::Song trial = song;
		deluge::project::reset_unheld_record_edits();
		const LaneWriteScope edit{LaneWrite::Edit};
		rename(trial, Recorder{tx}.sink<OutputRecords>(trial), "b");
		expect(deluge::project::unheld_record_edits()).to_equal(1U);
	});

	it("notes nothing of a write to a store its recorder quiets", _ {
		deluge::project::Song song = song_with_output();
		Transaction tx{song};
		const Recorder quiet = Recorder{tx}.quieting(StoreSet::of<OutputRecords>());
		const LaneWriteScope edit{LaneWrite::Edit};
		rename(song, quiet.sink<OutputRecords>(song), "b");
		expect(tx.empty()).to_be_true();
	});

	it("counts a write to a store its recorder quiets as no unheld edit", _ {
		deluge::project::Song song = song_with_output();
		const Recorder quiet = Recorder::shielding(song, StoreSet::of<OutputRecords>());
		deluge::project::reset_unheld_record_edits();
		const LaneWriteScope edit{LaneWrite::Edit};
		rename(song, quiet.sink<OutputRecords>(song), "b");
		expect(deluge::project::unheld_record_edits()).to_equal(0U);
	});

	it("notes a store its recorder does not quiet", _ {
		deluge::project::Song song = song_with_output();
		Transaction tx{song};
		const Recorder quiet = Recorder{tx}.quieting(StoreSet::of<TrackRecords>());
		const LaneWriteScope edit{LaneWrite::Edit};
		rename(song, quiet.sink<OutputRecords>(song), "b");
		expect(tx.pairs().of<OutputRecords>().size()).to_equal(1UZ);
	});

	it("notes afresh after take", _ {
		deluge::project::Song song = song_with_output();
		Transaction tx{song};
		const LaneWriteScope edit{LaneWrite::Edit};
		rename(song, Recorder{tx}.sink<OutputRecords>(song), "b");
		(void)tx.take();
		rename(song, Recorder{tx}.sink<OutputRecords>(song), "c");
		const CapturedVersions got = tx.take();
		expect(std::pair{got.of<OutputRecords>()[0].before->identity->name, got.of<OutputRecords>()[0].after->identity->name})
		    .to_equal(std::pair{std::string{"b"}, std::string{"c"}});
	});

	it("notes each store's pairs in store order", _ {
		deluge::project::Song song = song_with_output();
		const DocNoteRow& row = clip_row(song);
		const ParamAddress volume = master_volume(song);
		Transaction tx{song};
		{
			const LaneWriteScope edit{LaneWrite::Edit};
			rename(song, Recorder{tx}.sink<OutputRecords>(song), "b");
			(void)song.topology.add_track(Track{.id = TrackId{5}}, Recorder{tx}.sink<TrackRecords>(song), Recorder{tx}.sink<TrackOrderRecord>(song));
			song.write_clip_fields(deluge::project::ClipId{kClip}, tx)->name = "c";
			song.note_row(row, tx);
			song.clip_structure.find(kClip)->find_row(kRow)->muted = true;
			(void)song.resolve_param(volume, tx)->write_nodes().insertSorted(0);
			song.settings.write(Recorder{tx}.sink<SongSettingsRecord>(song))->clock_scale = 2;
			(void)song.mappings.learn(deluge::project::Mapping{}, Recorder{tx}.sink<MappingRecords>(song));
		}
		const CapturedVersions got = tx.pairs();
		expect(got.of<OutputRecords>()[0].key).to_equal(kOutput);
		expect(got.of<TrackRecords>()[0].key).to_equal(TrackId{5});
		expect(got.of<TrackOrderRecord>().size()).to_equal(1UZ);
		expect(got.of<ClipFieldRecords>()[0].key).to_equal(kClip);
		expect(got.of<NoteRowRecords>()[0].key.row).to_equal(kRow);
		expect(got.of<ParamLaneRecords>()[0].key).to_equal(volume);
		expect(got.of<SongSettingsRecord>().size()).to_equal(1UZ);
		expect(got.of<MappingRecords>().size()).to_equal(1UZ);
	});

	it("notes a drum's, the master chain's and the mapping table's version before a write", _ {
		deluge::project::Song song;
		{
			const LaneWriteScope seed{LaneWrite::Fresh};
			song.drum_structure.write(5, kUnrecorded)->identity.write().name = "A";
		}
		Transaction tx{song};
		{
			const LaneWriteScope edit{LaneWrite::Edit};
			song.drum_structure.write(5, Recorder{tx}.sink<DrumRecords>(song))->identity.write().name = "B";
			song.master_effects.write(Recorder{tx}.sink<MasterChainRecord>(song))->filter_type = 2;
			(void)song.mappings.learn(deluge::project::Mapping{}, Recorder{tx}.sink<MappingRecords>(song));
		}
		const CapturedVersions got = tx.take();
		const auto& drums = got.of<DrumRecords>();
		expect(drums.size()).to_equal(1UZ);
		expect(std::pair{drums[0].before->identity->name, drums[0].after->identity->name})
		    .to_equal(std::pair{std::string{"A"}, std::string{"B"}});
		expect(std::pair{got.of<MasterChainRecord>().size(), got.of<MappingRecords>().size()})
		    .to_equal(std::pair{1UZ, 1UZ});
	});

	it("notes a clip mode write, whose restore puts the old version back", _ {
		deluge::project::Song song;
		{
			const LaneWriteScope seed{LaneWrite::Fresh};
			song.clip_modes.write(7, kUnrecorded)->in_scale_mode = true;
		}
		Transaction tx{song};
		{
			const LaneWriteScope edit{LaneWrite::Edit};
			song.clip_modes.write(7, Recorder{tx}.sink<ClipModeRecords>(song))->in_scale_mode = false;
		}
		const CapturedVersions got = tx.take();
		const auto& modes = got.of<ClipModeRecords>();
		expect(modes.size()).to_equal(1UZ);
		expect(std::pair{modes[0].before->in_scale_mode, modes[0].after->in_scale_mode})
		    .to_equal(std::pair{true, false});
		{
			const LaneWriteScope undo{LaneWrite::Undo};
			ClipModeRecords::restore(song, 7, modes[0].before, kUnrecorded);
		}
		expect(song.clip_modes.find(7)->in_scale_mode).to_be_true();
	});

	it("notes a clip's param manager", _ {
		deluge::project::Song song;
		{
			const LaneWriteScope seed{LaneWrite::Fresh};
			(void)song.clip_params.write(1, kUnrecorded);
		}
		Transaction tx{song};
		{
			const LaneWriteScope edit{LaneWrite::Edit};
			song.clip_params.write(1, Recorder{tx}.sink<ClipParamRecords>(song))
			    .cables.push_back(deluge::project::DocCable{.depth = ParamId{7}, .polarity = 1});
		}
		const CapturedVersions got = tx.take();
		const auto& pairs = got.of<ClipParamRecords>();
		expect(pairs.size()).to_equal(1UZ);
		if (pairs.size() == 1) {
			expect(std::pair{pairs[0].before->cables.size(), pairs[0].after->cables.size()}).to_equal(std::pair{0UZ, 1UZ});
		}
	});

	it("notes a backed param manager made in the transaction with no before", _ {
		deluge::project::Song song;
		Transaction tx{song};
		{
			const LaneWriteScope edit{LaneWrite::Edit};
			(void)song.backed_params.write(OwnerId::instrument(2), 3, Recorder{tx}.sink<BackedParamRecords>(song));
		}
		const CapturedVersions got = tx.take();
		const auto& pairs = got.of<BackedParamRecords>();
		expect(pairs.size()).to_equal(1UZ);
		if (pairs.size() == 1) {
			expect(std::pair{static_cast<bool>(pairs[0].before), static_cast<bool>(pairs[0].after)})
			    .to_equal(std::pair{false, true});
		}
	});

	it("notes the very version a record held before its first write, and the one it holds now", _ {
		deluge::project::Song song = song_with_output();
		const auto was = song.output_structure.version(kOutput);
		Transaction tx{song};
		const LaneWriteScope edit{LaneWrite::Edit};
		rename(song, Recorder{tx}.sink<OutputRecords>(song), "b");
		rename(song, Recorder{tx}.sink<OutputRecords>(song), "c");
		const CapturedVersions got = tx.take();
		expect(std::pair{got.of<OutputRecords>()[0].before.get(), got.of<OutputRecords>()[0].after.get()})
		    .to_equal(std::pair{was.get(), song.output_structure.version(kOutput).get()});
	});

	it("copies a noted record's part pointers and the one part written", _ {
		deluge::project::Song song = song_with_output();
		Transaction tx{song};
		{
			const LaneWriteScope edit{LaneWrite::Edit};
			rename(song, Recorder{tx}.sink<OutputRecords>(song), "b");
		}
		const CapturedVersions got = tx.take();
		const DocOutput& before = *got.of<OutputRecords>()[0].before;
		const DocOutput& after = *got.of<OutputRecords>()[0].after;
		expect(after.instrument.version().get()).to_equal(before.instrument.version().get());
		expect(after.identity.version().get()).not_().to_equal(before.identity.version().get());
	});

	it("notes nothing of a trial copy's baselines", _ {
		deluge::project::Song song;
		Transaction tx{song};
		deluge::project::Song trial = song;
		{
			const LaneWriteScope scope{LaneWrite::Edit};
			deluge::project::set_baseline(trial, OwnerId::instrument(7), kVolume, 1, tx);
		}
		expect(tx.empty()).to_be_true();
	});

	it("notes an owner's baselines replaced", _ {
		deluge::project::Song song;
		Transaction tx{song};
		{
			const LaneWriteScope scope{LaneWrite::Edit};
			deluge::project::set_baseline(song, OwnerId::instrument(7), kVolume, 1, tx);
		}
		const CapturedVersions got = tx.take();
		expect(got.of<BaselineRecords>().size()).to_equal(1UZ);
		expect(std::pair{static_cast<bool>(got.of<BaselineRecords>()[0].before), got.of<BaselineRecords>()[0].after->params.size()})
		    .to_equal(std::pair{false, 1UZ});
	});

	it("notes a record made with no before and a record erased with no after", _ {
		deluge::project::Song song = song_with_output();
		Transaction tx{song};
		{
			const LaneWriteScope scope{LaneWrite::Edit};
			song.output_structure.write(kOutput + 1, Recorder{tx}.sink<OutputRecords>(song))->identity.write().name = "made";
			song.output_structure.remove(kOutput, Recorder{tx}.sink<OutputRecords>(song));
		}
		const CapturedVersions got = tx.take();
		expect(got.of<OutputRecords>().size()).to_equal(2UZ);
		for (const auto& pair : got.of<OutputRecords>()) {
			const std::pair<bool, bool> held = pair.key == kOutput ? std::pair{true, false} : std::pair{false, true};
			expect(std::pair{static_cast<bool>(pair.before), static_cast<bool>(pair.after)}).to_equal(held);
		}
	});

	it("notes a track added with no before", _ {
		deluge::project::Song song;
		Transaction tx{song};
		{
			const LaneWriteScope scope{LaneWrite::Edit};
			(void)song.topology.add_track(Track{.id = TrackId{7}}, Recorder{tx}.sink<TrackRecords>(song), Recorder{tx}.sink<TrackOrderRecord>(song));
			song.topology.write_track(TrackId{7}, Recorder{tx}.sink<TrackRecords>(song)).value()->instances.insert(Instance{.id = InstanceId{1}});
		}
		const CapturedVersions got = tx.take();
		expect(got.of<TrackRecords>().size()).to_equal(1UZ);
		expect(std::pair{static_cast<bool>(got.of<TrackRecords>()[0].before), got.of<TrackRecords>()[0].after->instances.size()})
		    .to_equal(std::pair{false, 1UZ});
	});

	it("notes the order and the track a remove writes", _ {
		deluge::project::Song song;
		for (const uint32_t id : {1U, 2U, 3U}) {
			(void)song.topology.add_track(Track{.id = TrackId{id}}, kUnrecorded, kUnrecorded);
		}
		const auto two = song.topology.track_version(TrackId{2});
		const auto order = song.topology.order_version();
		Transaction tx{song};
		{
			const LaneWriteScope scope{LaneWrite::Edit};
			song.topology.remove_track(TrackId{2}, Recorder{tx}.sink<TrackRecords>(song), Recorder{tx}.sink<TrackOrderRecord>(song));
		}
		const CapturedVersions got = tx.take();
		const auto& tracks = got.of<TrackRecords>();
		expect(tracks.size()).to_equal(1UZ);
		expect(std::pair{tracks[0].before.get(), static_cast<bool>(tracks[0].after)}).to_equal(std::pair{two.get(), false});
		const auto& orders = got.of<TrackOrderRecord>();
		expect(orders.size()).to_equal(1UZ);
		expect(std::pair{orders[0].before.get(), orders[0].after->size()}).to_equal(std::pair{order.get(), 2UZ});
	});

	it("restores a track's version, and erases a track restored to none", _ {
		deluge::project::Song song;
		(void)song.topology.add_track(Track{.id = TrackId{7}}, kUnrecorded, kUnrecorded);
		const auto held = song.topology.track_version(TrackId{7});
		song.topology.write_track(TrackId{7}, kUnrecorded).value()->instances.insert(Instance{.id = InstanceId{1}});
		song.topology.restore_track(TrackId{7}, held, kUnrecorded);
		expect(song.topology.track(TrackId{7})->instances.size()).to_equal(0UZ);
		song.topology.restore_track(TrackId{7}, {}, kUnrecorded);
		expect(song.topology.track(TrackId{7})).to_be_null();
		song.topology.restore_track(TrackId{7}, held, kUnrecorded);
		expect(song.topology.track(TrackId{7})).not_().to_be_null();
	});

	it("restores a lane's nodes and clip offset as one compound edit", _ {
		deluge::project::Song song;
		const ParamAddress volume = master_volume(song);
		deluge::project::DocAutoParam lane;
		lane.clip_offset = 5;
		(void)lane.write_nodes().insertSorted(0);
		const int kernels = deluge::project::test::counts.kernels;
		const int lone = deluge::project::test::counts.lone_node_edits;
		ParamLaneRecords::restore(song, volume, deluge::project::Shared<deluge::project::DocAutoParam>::make(lane), kUnrecorded);
		expect(std::pair{deluge::project::test::counts.kernels, deluge::project::test::counts.lone_node_edits})
		    .to_equal(std::pair{kernels + 1, lone});
		expect(song.resolve_param(volume, kUnrecorded)->clip_offset).to_equal(int64_t{5});
	});

	it("reads a lane its owner does not hold as no version", _ {
		const deluge::project::Song song;
		const ParamAddress volume{OwnerId::song(), deluge::project::ParamSpace::ENGINE, ParamId{129}};
		expect(static_cast<bool>(ParamLaneRecords::live(song, volume))).to_equal(false);
	});

	it("restores a lane its owner cannot drop to no version as unautomated at offset 0", _ {
		deluge::project::Song song;
		const ParamAddress volume = master_volume(song);
		song.resolve_param(volume, kUnrecorded)->clip_offset = 7;
		ParamLaneRecords::restore(song, volume, {}, kUnrecorded);
		const deluge::project::DocAutoParam& lane = *song.resolve_param(volume, kUnrecorded);
		expect(std::pair{lane.clip_offset, lane.nodes().size()}).to_equal(std::pair{int64_t{0}, size_t{0}});
	});
});
// clang-format on

CPPSPEC_SPEC(transaction)
