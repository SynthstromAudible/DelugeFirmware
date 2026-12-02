// A take's clip on the channel: the render notes it pending, in no list; walks and id look-ups still reach it; the
// commit hands it to the model by id, which lists it; a song that goes frees its pending clips.

#include "model/channel/instance_copy.h"
#include "model/clip/instrument_clip.h"
#include "model/model_stack.h"
#include "model/song/song.h"

#include "support/song_fixture.h"

#include "cppspec.hpp"

#include "support/spec_main.h"

#include <cstdint>
#include <vector>

using namespace deluge::ui::scenes;

namespace {

/// A clone of @p f's clip built in no list, as the render builds a take's.
Clip* take_of(spec::SongFixture& f) {
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* stack = setupModelStackWithTimelineCounter(memory, f.song, f.clip);
	(void)f.clip->clone(stack, false);
	return static_cast<Clip*>(stack->getTimelineCounter());
}

std::vector<Clip*> pending_of(const Song& song) {
	const deluge::channel::PendingTakeClips pending = deluge::channel::pending_take_clips(song);
	return {pending.begin(), pending.end()};
}

std::vector<uint32_t> arrangement_ids(const Song& song) {
	std::vector<uint32_t> ids;
	for (const Clip* clip : song.live.clips.arrangement_only_clips) {
		ids.push_back(clip->id());
	}
	return ids;
}

} // namespace

// clang-format off
describe take_clips("a take's clips on the channel", ${
	it("keeps a take's clip pending, found by id, until the commit hands it to the model by id", _ {
		spec::SongFixture f = spec::make_synth_song();
		Clip* take = take_of(f);
		const deluge::channel::TakeClipCounts before = deluge::channel::take_clip_counts();
		expect(deluge::channel::note_take_clip(*take)).to_equal(true);
		expect(pending_of(*f.song)).to_equal(std::vector<Clip*>{take});
		expect(f.song->live.clips.arrangement_only_clips.size()).to_equal(std::size_t{0});
		expect(f.song->clipForId(take->id())).to_equal(take);
		deluge::channel::hand_in_take_clips(*f.song);
		expect(arrangement_ids(*f.song)).to_equal(std::vector<uint32_t>{take->id()});
		expect(f.song->live.clips.arrangement_only_clips[0]).to_equal(take);
		expect(pending_of(*f.song).size()).to_equal(std::size_t{0});
		expect(deluge::channel::take_clip_counts().handed_in).to_equal(before.handed_in + 1);
		expect(deluge::channel::take_clip_counts().listed_early).to_equal(before.listed_early);
	});

	it("refuses a take's clip with the pending list full, and has room again once the commit hands them in", _ {
		spec::SongFixture f = spec::make_synth_song();
		for (std::size_t i = 0; i < deluge::channel::kPendingTakeClips; i++) {
			expect(deluge::channel::note_take_clip(*take_of(f))).to_equal(true);
		}
		expect(deluge::channel::has_take_clip_room()).to_equal(false);
		Clip* refused = take_of(f);
		expect(deluge::channel::note_take_clip(*refused)).to_equal(false);
		f.song->deleteClipObject(refused, false, InstrumentRemoval::NONE);
		deluge::channel::hand_in_take_clips(*f.song);
		expect(deluge::channel::has_take_clip_room()).to_equal(true);
		expect(f.song->live.clips.arrangement_only_clips.size()).to_equal(deluge::channel::kPendingTakeClips);
	});

	it("leaves another song's take clip pending, and frees it with that song", _ {
		spec::SongFixture f = spec::make_synth_song();
		spec::SongFixture g = spec::make_synth_song();
		Clip* take = take_of(g);
		expect(deluge::channel::note_take_clip(*take)).to_equal(true);
		deluge::channel::hand_in_take_clips(*f.song);
		expect(f.song->live.clips.arrangement_only_clips.size()).to_equal(std::size_t{0});
		expect(pending_of(*g.song)).to_equal(std::vector<Clip*>{take});
		deluge::channel::free_pending_take_clips(*g.song);
		expect(pending_of(*g.song).size()).to_equal(std::size_t{0});
		expect(deluge::channel::has_take_clip_room()).to_equal(true);
	});
});
// clang-format on

DELUGE_SPEC(take_clips_spec, take_clips)
