// Each clip's place is a record of its own (project::ClipPlaces): the runtime lists follow the places by difference at
// the end of the operation that wrote or restored them, a load adopts the lists unnoted, and the code that still
// changes the runtime lists itself records the change into the step that is open.

#include "definitions_cxx.hpp"
#include "gui/ui/ui.h"
#include "gui/views/session_root.h"
#include "model/action/action_logger.h"
#include "model/clip/clip_array.h"
#include "model/clip/clip_reconciler.h"
#include "model/clip/clip_writes.h"
#include "model/clip/instrument_clip.h"
#include "model/clip/unlisted_clips.h"
#include "model/edits/clip_edits.h"
#include "model/edits/edit.h"
#include "model/edits/record_pairs.h"
#include "model/edits/recording.h"
#include "model/edits/reversible_edit.h"
#include "model/edits/track_edits.h"
#include "model/edits/write_recorder.h"
#include "model/song/song.h"
#include "project/arrangement.h"
#include "project/capture_stores.h"
#include "project/captured_versions.h"
#include "project/lane_write_scope.h"
#include "project/topology/ids.h"

#include "support/song_fixture.h"

#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <span>
#include <utility>
#include <vector>

#include "cppspec.hpp"
#include "support/spec_main.h"

import deluge.project.clip_places;
import deluge.project.transaction;

using namespace deluge::ui::scenes;
using deluge::edits::AddClip;
using deluge::edits::Context;
using deluge::project::ClipId;
using deluge::project::ClipPlaceRecords;
using deluge::project::TrackId;

namespace {

std::vector<uint32_t> ids_of(const ClipArray& array) {
	std::vector<uint32_t> ids;
	for (const Clip* clip : array) {
		ids.push_back(clip->id());
	}
	return ids;
}

std::vector<uint32_t> ids_of(std::span<const ClipId> list) {
	std::vector<uint32_t> ids;
	for (const ClipId id : list) {
		ids.push_back(std::to_underlying(id));
	}
	return ids;
}

TrackId track_of(const spec::SongFixture& f) {
	return TrackId{f.instrument->id().value_or(0)};
}

/// Adds a clone of @p f's clip to the session list at @p index, as an Edit does with no step; @return the clone.
Clip* add_clone(spec::SongFixture& f, int32_t index) {
	Context ctx{*f.song, f.song->project};
	const deluge::project::LaneWriteScope seed1{deluge::project::LaneWrite::Fresh}; // the spec's seed
	AddClip add{track_of(f), deluge::model::ClipList::Session, index, ClipId{f.clip->id()}};
	(void)add.apply(ctx);
	return f.song->live.clips.session_clips[index];
}

} // namespace

// clang-format off
describe clip_place_records("clip place records", ${
	it("lists a clip by its place record", _ {
		spec::SongFixture f = spec::make_synth_song();
		Clip* clone = add_clone(f, 0);
		expect(ids_of(f.song->project.clip_places.session())).to_equal(ids_of(f.song->live.clips.session_clips));
		expect(ids_of(f.song->live.clips.session_clips).front()).to_equal(clone->id());
	});

	it("stops and keeps unlisted a clip whose place a restore erases", _ {
		spec::SongFixture f = spec::make_synth_song();
		Clip* clone = add_clone(f, 1);
		const ClipId id{clone->id()};
		clone->activeIfNoSolo = true;
		auto& slot = f.song->project.arrangement.session_macros[3];
		slot.kind = deluge::project::SessionMacroKind::CLIP_LAUNCH;
		slot.clip_id = clone->id();
		deluge::project::CapturedVersions pairs;
		pairs.of<ClipPlaceRecords>().push_back(
		    {.key = id, .before = {}, .after = f.song->project.clip_places.version(id)});
		deluge::edits::RecordPairs undo_of{std::move(pairs)};
		Context ctx{*f.song, f.song->project};
		// Held as a step would hold it: its pairs make the clip's place again, so it keeps the clip
		std::expected<deluge::edits::Inverse, Error> redo = std::unexpected(Error::BUG);
		{
			const deluge::project::LaneWriteScope scope{deluge::project::LaneWrite::Undo};
			redo = undo_of.apply(ctx);
		}
		expect(redo.has_value()).to_be_true();
		expect(ids_of(f.song->live.clips.session_clips)).to_equal(std::vector<uint32_t>{f.clip->id()});
		expect(f.song->live.unlisted_clips.holds(id)).to_be_true();
		expect(clone->activeIfNoSolo).to_be_false();
		const std::optional<deluge::model::ClipLaunch> launch = f.song->live.unlisted_clips.launch_at_removal(id);
		expect(launch.has_value()).to_be_true();
		expect(launch.value_or(deluge::model::ClipLaunch{}).active_if_no_solo).to_be_true();
		expect(launch.value_or(deluge::model::ClipLaunch{}).launch_macros).to_equal(uint8_t{1U << 3U});
	});

	it("a load leaves no step and nothing for the clips stage", _ {
		spec::SongFixture f = spec::make_synth_song();
		(void)add_clone(f, 1);
		actionLogger.deleteAllLogs();
		deluge::model::clip_writes::adopt_all(*f.song);
		expect(actionLogger.firstAction[BEFORE]).to_be_null();
		expect(f.song->project.clip_places.take_written().empty()).to_be_true();
		expect(f.song->live.clip_stage.clone_sources.empty()).to_be_true();
		expect(f.song->live.clip_stage.moved.empty()).to_be_true();
		expect(ids_of(f.song->project.clip_places.session())).to_equal(ids_of(f.song->live.clips.session_clips));
	});

	it("follows a track move once", _ {
		spec::SongFixture f = spec::make_synth_song();
		(void)spec::add_session_synth(f, "SECOND");
		changeRootUI(&sessionView);
		actionLogger.deleteAllLogs();
		const TrackId first = f.song->project.topology.tracks().front().id;
		Context ctx{*f.song, f.song->project};
		deluge::edits::MoveTrack move{first, 1};
		const uint32_t runs = f.song->live.track_list.runs;
		expect(deluge::edits::apply(ctx, move, deluge::edits::kTrackStep)).to_equal(Error::NONE);
		expect(std::pair{f.song->live.track_list.runs - runs, f.song->project.topology.tracks().back().id})
		    .to_equal(std::pair{uint32_t{1}, first});
		actionLogger.deleteAllLogs();
	});
});
// clang-format on

DELUGE_SPEC(clip_place_records_spec, clip_place_records)
