// The clip lists are the model's: an Edit's write to them is what the clips stage makes the runtime follow (a clip
// added as a clone, a dropped clip kept unlisted and taken back, the order), and a record-only write never moves it.

#include "model/clip/clip_array.h"
#include "model/clip/clip_reconciler.h"
#include "model/clip/clip_writes.h"
#include "model/clip/instrument_clip.h"
#include "model/clip/unlisted_clips.h"
#include "model/project_bridge/topology_bridge.h"
#include "model/song/song.h"
#include "project/lane_write_scope.h"
#include "project/topology/ids.h"
#include "project/topology/topology.h"

#include "support/song_fixture.h"

#include <cstddef>
#include <cstdint>
#include <span>
#include <utility>
#include <vector>

#include "cppspec.hpp"
#include "support/spec_main.h"

using namespace deluge::ui::scenes;
using deluge::project::ClipId;
using deluge::project::TrackId;
namespace clip_writes = deluge::model::clip_writes;

namespace {

/// The ids of @p array's clips, in order.
std::vector<uint32_t> runtime_ids(const ClipArray& array) {
	std::vector<uint32_t> ids;
	for (const Clip* clip : array) {
		ids.push_back(clip->id());
	}
	return ids;
}

/// The ids of a record list, in order.
std::vector<uint32_t> record_ids(std::span<const ClipId> list) {
	std::vector<uint32_t> ids;
	for (const ClipId id : list) {
		ids.push_back(std::to_underlying(id));
	}
	return ids;
}

/// Clip places flattened for comparison: the session ids, a separator, the arrangement-only ids, a separator, then
/// each clip's id and track, in list order.
std::vector<uint32_t> clip_shape(const deluge::project::ClipPlaces& places) {
	constexpr uint32_t kSeparator = 0xFFFFFFFF;
	std::vector<uint32_t> shape = record_ids(places.session());
	shape.push_back(kSeparator);
	for (const uint32_t id : record_ids(places.arrangement_only())) {
		shape.push_back(id);
	}
	shape.push_back(kSeparator);
	for (const std::span<const ClipId> list : {places.session(), places.arrangement_only()}) {
		for (const ClipId id : list) {
			shape.push_back(std::to_underlying(id));
			shape.push_back(std::to_underlying(places.track_of(id).value_or(TrackId{0})));
		}
	}
	return shape;
}

/// The clip shape a rebuild from @p song's runtime reads.
std::vector<uint32_t> runtime_shape(Song& song) {
	return clip_shape(deluge::bridge::read_clip_places(song));
}

TrackId track_of(const spec::SongFixture& f) {
	return TrackId{f.instrument->id().value_or(0)};
}

/// A second session clip on @p f's synth, cloned from its first and adopted, so the song has two.
Clip* second_clip(spec::SongFixture& f) {
	const ClipId id = f.song->project.topology.mint_clip();
	deluge::model::clone_source(*f.song, id, ClipId{f.clip->id()});
	clip_writes::insert(*f.song, id, deluge::model::ClipList::Session, track_of(f), 1);
	return f.song->live.clips.session_clips[1];
}

} // namespace

// clang-format off
describe clip_reconciler("the clips stage: the runtime lists follow the model's", ${
	it("adds a clip an Edit wrote as a clone: under its id, on the source's track, with the source's length", _ {
		spec::SongFixture f = spec::make_synth_song();
		const deluge::project::LaneWriteScope seed{deluge::project::LaneWrite::Fresh}; // the spec writes as an Edit would
		f.clip->setLoopLength(f.clip->loopLength() * 2);
		const ClipId id = f.song->project.topology.mint_clip();
		deluge::model::clone_source(*f.song, id, ClipId{f.clip->id()});
		clip_writes::insert(*f.song, id, deluge::model::ClipList::Session, track_of(f), 1);
		expect(runtime_ids(f.song->live.clips.session_clips))
		    .to_equal(std::vector<uint32_t>{f.clip->id(), std::to_underlying(id)});
		Clip* clone = f.song->live.clips.session_clips[1];
		expect(clone).not_().to_equal(static_cast<Clip*>(f.clip));
		expect(clone->output).to_equal(static_cast<Output*>(f.instrument));
		expect(clone->loopLength()).to_equal(f.clip->loopLength());
		expect(runtime_shape(*f.song)).to_equal(clip_shape(f.song->project.clip_places));
	});

	it("keeps unlisted a clip an Edit removed, and takes the same object back when one re-adds its id, stopped", _ {
		spec::SongFixture f = spec::make_synth_song();
		const deluge::project::LaneWriteScope seed{deluge::project::LaneWrite::Fresh}; // the spec writes as an Edit would
		Clip* clip = second_clip(f);
		const ClipId id{clip->id()};
		clip->activeIfNoSolo = true;
		clip_writes::remove(*f.song, id);
		expect(runtime_ids(f.song->live.clips.session_clips)).to_equal(std::vector<uint32_t>{f.clip->id()});
		expect(f.song->live.unlisted_clips.holds(id)).to_equal(true);
		expect(runtime_shape(*f.song)).to_equal(clip_shape(f.song->project.clip_places));
		clip_writes::insert(*f.song, id, deluge::model::ClipList::Session, track_of(f), 0);
		expect(runtime_ids(f.song->live.clips.session_clips))
		    .to_equal(std::vector<uint32_t>{std::to_underlying(id), f.clip->id()});
		expect(f.song->live.clips.session_clips[0]).to_equal(clip);
		expect(clip->output).to_equal(static_cast<Output*>(f.instrument));
		expect(clip->activeIfNoSolo).to_equal(false);
		expect(f.song->live.unlisted_clips.holds(id)).to_equal(false);
		expect(runtime_shape(*f.song)).to_equal(clip_shape(f.song->project.clip_places));
	});

	it("puts the runtime session list in the model's order", _ {
		spec::SongFixture f = spec::make_synth_song();
		const deluge::project::LaneWriteScope seed{deluge::project::LaneWrite::Fresh}; // the spec writes as an Edit would
		Clip* clip = second_clip(f);
		clip_writes::move_session(*f.song, ClipId{clip->id()}, 0);
		expect(runtime_ids(f.song->live.clips.session_clips)).to_equal(std::vector<uint32_t>{clip->id(), f.clip->id()});
		expect(runtime_shape(*f.song)).to_equal(clip_shape(f.song->project.clip_places));
	});

	it("moves a clip to the arrangement-only list and back", _ {
		spec::SongFixture f = spec::make_synth_song();
		const deluge::project::LaneWriteScope seed{deluge::project::LaneWrite::Fresh}; // the spec writes as an Edit would
		Clip* clip = second_clip(f);
		const ClipId id{clip->id()};
		clip->activeIfNoSolo = true;
		clip_writes::to_arrangement_only(*f.song, id);
		expect(clip->activeIfNoSolo).to_equal(false);
		expect(runtime_ids(f.song->live.clips.session_clips)).to_equal(std::vector<uint32_t>{f.clip->id()});
		expect(runtime_ids(f.song->live.clips.arrangement_only_clips)).to_equal(std::vector<uint32_t>{clip->id()});
		expect(f.song->live.unlisted_clips.holds(id)).to_equal(false);
		clip_writes::to_session(*f.song, id, 0);
		expect(runtime_ids(f.song->live.clips.session_clips)).to_equal(std::vector<uint32_t>{clip->id(), f.clip->id()});
		expect(f.song->live.clips.arrangement_only_clips.size()).to_equal(std::size_t{0});
		expect(runtime_shape(*f.song)).to_equal(clip_shape(f.song->project.clip_places));
	});

	it("leaves the runtime alone after a record-only write, whatever the lists hold", _ {
		spec::SongFixture f = spec::make_synth_song();
		const deluge::project::LaneWriteScope seed{deluge::project::LaneWrite::Fresh}; // the spec writes as an Edit would
		InstrumentClip* unrecorded = spec::detail::make_session_clip(f.song); // in the runtime list, not the records
		clip_writes::forget(*f.song, ClipId{0xFFFF});
		expect(f.song->live.clips.session_clips[0]).to_equal(static_cast<Clip*>(unrecorded));
		expect(f.song->live.unlisted_clips.holds(ClipId{unrecorded->id()})).to_equal(false);
		clip_writes::adopt(*f.song, *unrecorded);
		expect(record_ids(f.song->project.clip_places.session()))
		    .to_equal(std::vector<uint32_t>{unrecorded->id(), f.clip->id()});
	});
});
// clang-format on

DELUGE_SPEC(clip_reconciler_spec, clip_reconciler)
