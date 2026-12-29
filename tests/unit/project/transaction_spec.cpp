#include "plugin/types/param.h"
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

#include <cppspec.hpp>

import std;
import deluge.project.transaction;

using deluge::plugin::ParamId;
using deluge::project::CapturedVersions;
using deluge::project::ClipFieldRecords;
using deluge::project::DocClip;
using deluge::project::DocNoteRow;
using deluge::project::kUnrecorded;
using deluge::project::LaneWrite;
using deluge::project::LaneWriteScope;
using deluge::project::MappingRecords;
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
		rename(song, tx.sink<OutputRecords>(), "b");
		rename(song, tx.sink<OutputRecords>(), "c");
		const CapturedVersions got = tx.pairs();
		expect(got.of<OutputRecords>().size()).to_equal(1UZ);
		expect(std::pair{got.of<OutputRecords>()[0].before->identity->name, got.of<OutputRecords>()[0].after->identity->name})
		    .to_equal(std::pair{std::string{"a"}, std::string{"c"}});
	});

	it("leaves out an output written back to its first version", _ {
		deluge::project::Song song = song_with_output();
		Transaction tx{song};
		const LaneWriteScope edit{LaneWrite::Edit};
		rename(song, tx.sink<OutputRecords>(), "b");
		rename(song, tx.sink<OutputRecords>(), "a");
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
		rename(song, tx.sink<OutputRecords>(), "b");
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
		rename(song, tx.sink<OutputRecords>(), "b");
		(void)tx.take();
		rename(song, tx.sink<OutputRecords>(), "c");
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
			rename(song, tx.sink<OutputRecords>(), "b");
			(void)song.topology.add_track(Track{.id = TrackId{5}}, tx.sink<TrackRecords>(), tx.sink<TrackOrderRecord>());
			song.write_clip_fields(deluge::project::ClipId{kClip}, tx)->name = "c";
			song.note_row(row, tx);
			song.clip_structure.find(kClip)->find_row(kRow)->muted = true;
			(void)song.resolve_param(volume, tx)->write_nodes().insertSorted(0);
			song.settings.write(tx.sink<SongSettingsRecord>())->clock_scale = 2;
			(void)song.mappings.learn(deluge::project::Mapping{}, tx.sink<MappingRecords>());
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
});
// clang-format on

CPPSPEC_SPEC(transaction)
