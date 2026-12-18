// A made clip on the channel: the render notes it pending, in no list; walks and id look-ups still reach it; the
// commit hands it to the model by id, which lists it; a song that goes frees its pending clips.

#include "definitions_cxx.hpp"
#include "model/channel/instance_copy.h"
#include "model/clip/clip_writes.h"
#include "model/clip/instrument_clip.h"
#include "model/model_stack.h"
#include "model/song/song.h"
#include "modulation/params/staged_repeat.h"
#include "processing/engines/audio_engine.h"

#include "project/topology/ids.h"
#include "support/song_fixture.h"

#include <cstddef>
#include <cstdint>
#include <vector>

#include "cppspec.hpp"
#include "support/spec_main.h"

using namespace deluge::ui::scenes;
using deluge::channel::MadeKind;

namespace {
constexpr auto ARR = deluge::model::ClipList::ARRANGEMENT_ONLY;
constexpr auto TAKE = MadeKind::TAKE;
} // namespace

namespace {

/// A clone of @p f's clip built in no list, as the render builds a take's.
Clip* take_of(spec::SongFixture& f) {
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* stack = setupModelStackWithTimelineCounter(memory, f.song, f.clip);
	(void)f.clip->clone(stack, false);
	return static_cast<Clip*>(stack->getTimelineCounter());
}

std::vector<Clip*> pending_of(const Song& song) {
	const deluge::channel::PendingMadeClips pending = deluge::channel::pending_made_clips(song);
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
describe made_clips("clips made in no list, on the channel", ${
	it("hands a pending session clip in at its place in the session list", _ {
		spec::SongFixture f = spec::make_synth_song();
		Clip* second = take_of(f);
		deluge::channel::hand_in_made_clips(*f.song); // nothing pending: nothing changes
		expect(deluge::channel::note_made_clip(*second, deluge::model::ClipList::SESSION, 1, MadeKind::OVERDUB))
		    .to_equal(true);
		deluge::channel::hand_in_made_clips(*f.song);
		Clip* overdub = take_of(f);
		expect(deluge::channel::note_made_clip(*overdub, deluge::model::ClipList::SESSION, 1, MadeKind::OVERDUB))
		    .to_equal(true);
		expect(f.song->live.clips.session_clips.size()).to_equal(std::size_t{2});
		expect(pending_of(*f.song)).to_equal(std::vector<Clip*>{overdub});
		const deluge::channel::PendingMadeClips pending = deluge::channel::pending_made_clips(*f.song);
		expect(pending.indexes[0]).to_equal(1);
		expect(f.song->clipForId(overdub->id())).to_equal(overdub);
		deluge::channel::hand_in_made_clips(*f.song);
		expect(f.song->live.clips.session_clips.size()).to_equal(std::size_t{3});
		expect(f.song->live.clips.session_clips[1]).to_equal(overdub);
		expect(f.song->live.clips.session_clips[2]).to_equal(second);
		expect(pending_of(*f.song).size()).to_equal(std::size_t{0});
	});

	it("keeps a take's clip pending, found by id, until the commit hands it to the model by id", _ {
		spec::SongFixture f = spec::make_synth_song();
		Clip* take = take_of(f);
		const deluge::channel::MadeClipCounts before = deluge::channel::made_clip_counts();
		expect(deluge::channel::note_made_clip(*take, ARR, 0, TAKE)).to_equal(true);
		expect(pending_of(*f.song)).to_equal(std::vector<Clip*>{take});
		expect(f.song->live.clips.arrangement_only_clips.size()).to_equal(std::size_t{0});
		expect(f.song->clipForId(take->id())).to_equal(take);
		deluge::channel::hand_in_made_clips(*f.song);
		expect(arrangement_ids(*f.song)).to_equal(std::vector<uint32_t>{take->id()});
		expect(f.song->live.clips.arrangement_only_clips[0]).to_equal(take);
		expect(pending_of(*f.song).size()).to_equal(std::size_t{0});
		expect(deluge::channel::made_clip_counts().handed_in).to_equal(before.handed_in + 1);
		expect(deluge::channel::made_clip_counts().listed_early).to_equal(before.listed_early);
	});

	it("refuses a take's clip with the pending list full, and has room again once the commit hands them in", _ {
		spec::SongFixture f = spec::make_synth_song();
		for (std::size_t i = 0; i < deluge::channel::kPendingMadeClips; i++) {
			expect(deluge::channel::note_made_clip(*take_of(f), ARR, 0, TAKE)).to_equal(true);
		}
		expect(deluge::channel::has_made_clip_room()).to_equal(false);
		Clip* refused = take_of(f);
		expect(deluge::channel::note_made_clip(*refused, ARR, 0, TAKE)).to_equal(false);
		f.song->deleteClipObject(refused, false, InstrumentRemoval::NONE);
		deluge::channel::hand_in_made_clips(*f.song);
		expect(deluge::channel::has_made_clip_room()).to_equal(true);
		expect(f.song->live.clips.arrangement_only_clips.size()).to_equal(deluge::channel::kPendingMadeClips);
	});

	it("leaves another song's take clip pending, and frees it with that song", _ {
		spec::SongFixture f = spec::make_synth_song();
		spec::SongFixture g = spec::make_synth_song();
		Clip* take = take_of(g);
		expect(deluge::channel::note_made_clip(*take, ARR, 0, TAKE)).to_equal(true);
		deluge::channel::hand_in_made_clips(*f.song);
		expect(f.song->live.clips.arrangement_only_clips.size()).to_equal(std::size_t{0});
		expect(pending_of(*g.song)).to_equal(std::vector<Clip*>{take});
		deluge::channel::free_pending_made_clips(*g.song);
		expect(pending_of(*g.song).size()).to_equal(std::size_t{0});
		expect(deluge::channel::has_made_clip_room()).to_equal(true);
	});

	it("finds a pending overdub not yet handed in, as the overdub look-ups do", _ {
		spec::SongFixture f = spec::make_synth_song();
		Clip* overdub = take_of(f);
		overdub->isPendingOverdub = true;
		expect(f.song->hasAnyPendingNextOverdubs()).to_equal(false);
		expect(deluge::channel::note_made_clip(*overdub, deluge::model::ClipList::SESSION, 0, MadeKind::OVERDUB))
		    .to_equal(true);
		expect(f.song->hasAnyPendingNextOverdubs()).to_equal(true);
		expect(f.song->getPendingOverdubWithOutput(f.instrument)).to_equal(overdub);
		deluge::channel::hand_in_made_clips(*f.song);
		expect(f.song->getPendingOverdubWithOutput(f.instrument)).to_equal(overdub);
	});

	it("drops a pending overdub still on the channel when pending overdubs are deleted", _ {
		spec::SongFixture f = spec::make_synth_song();
		Clip* overdub = take_of(f);
		overdub->isPendingOverdub = true;
		expect(deluge::channel::note_made_clip(*overdub, deluge::model::ClipList::SESSION, 0, MadeKind::OVERDUB))
		    .to_equal(true);
		expect(f.song->deletePendingOverdubs()).to_equal(true);
		expect(pending_of(*f.song).size()).to_equal(std::size_t{0});
		expect(f.song->live.clips.session_clips.size()).to_equal(std::size_t{1});
		expect(f.song->hasAnyPendingNextOverdubs()).to_equal(false);
	});

	it("frees a pending overdub the render noted dropped before it was handed in, at the job start", _ {
		spec::SongFixture f = spec::make_synth_song();
		Clip* overdub = take_of(f);
		overdub->isPendingOverdub = true;
		expect(deluge::channel::note_made_clip(*overdub, deluge::model::ClipList::SESSION, 0, MadeKind::OVERDUB))
		    .to_equal(true);
		expect(deluge::channel::note_dropped_clip(*overdub)).to_equal(true);
		expect(f.song->hasAnyPendingNextOverdubs()).to_equal(false);
		deluge::channel::remove_dropped_clips(*f.song);
		expect(pending_of(*f.song).size()).to_equal(std::size_t{0});
		expect(f.song->live.clips.session_clips.size()).to_equal(std::size_t{1});
	});

	it("leaves a drop to the job start when an Edit's commit hands the dropped overdub in first", _ {
		spec::SongFixture f = spec::make_synth_song();
		Clip* overdub = take_of(f);
		overdub->isPendingOverdub = true;
		expect(deluge::channel::note_made_clip(*overdub, deluge::model::ClipList::SESSION, 0, MadeKind::OVERDUB))
		    .to_equal(true);
		expect(deluge::channel::note_dropped_clip(*overdub)).to_equal(true);
		deluge::channel::commit_instance_copies(*f.song); // a gesture may hold a place in the list: nothing removed
		expect(f.song->live.clips.session_clips.size()).to_equal(std::size_t{2});
		expect(f.song->hasAnyPendingNextOverdubs()).to_equal(false);
		deluge::channel::remove_dropped_clips(*f.song);
		expect(f.song->live.clips.session_clips.size()).to_equal(std::size_t{1});
	});

	it("skips a listed overdub noted for removal, and removes it at the commit", _ {
		spec::SongFixture f = spec::make_synth_song();
		Clip* overdub = take_of(f);
		overdub->isPendingOverdub = true;
		expect(deluge::channel::note_made_clip(*overdub, deluge::model::ClipList::SESSION, 0, MadeKind::OVERDUB))
		    .to_equal(true);
		deluge::channel::hand_in_made_clips(*f.song);
		expect(f.song->live.clips.session_clips.size()).to_equal(std::size_t{2});
		expect(deluge::channel::note_dropped_clip(*overdub)).to_equal(true);
		expect(deluge::channel::dropped(*overdub)).to_equal(true);
		expect(f.song->hasAnyPendingNextOverdubs()).to_equal(false);
		const deluge::project::ClipId id{overdub->id()};
		deluge::channel::remove_dropped_clips(*f.song);
		expect(f.song->live.clips.session_clips.size()).to_equal(std::size_t{1});
		expect(f.song->project.topology.clips.contains(id)).to_equal(false);
		expect(f.song->live.unlisted_clips.holds(id)).to_equal(false);
	});

	it("keeps a next overdub staged for a pending continuous-layering overdub, and drops it once it is no longer pending", _ {
		spec::SongFixture f = spec::make_synth_song();
		Clip* overdub = take_of(f);
		overdub->isPendingOverdub = true;
		overdub->overdubNature = OverDubType::ContinuousLayering;
		expect(deluge::channel::note_made_clip(*overdub, deluge::model::ClipList::SESSION, 0, MadeKind::OVERDUB))
		    .to_equal(true);
		deluge::channel::hand_in_made_clips(*f.song);
		deluge::modulation::restageArrangementTakes(*f.song);
		Clip* spare = overdub->overdubSpare.load();
		expect(spare).not_().to_be_null();
		deluge::modulation::restageArrangementTakes(*f.song); // nothing republished: the same spare
		expect(overdub->overdubSpare.load()).to_equal(spare);
		overdub->setSection(7); // a clone takes its source's section: the spare is cloned again
		deluge::modulation::restageArrangementTakes(*f.song);
		expect(overdub->overdubSpare.load()).not_().to_be_null();
		expect(static_cast<int32_t>(overdub->overdubSpare.load()->section())).to_equal(7);
		AudioEngine::reclaimRetired();
		const std::size_t before = AudioEngine::retiredPending();
		overdub->isPendingOverdub = false;
		deluge::modulation::restageArrangementTakes(*f.song);
		expect(overdub->overdubSpare.load()).to_be_null();
		expect(AudioEngine::retiredPending()).to_be_greater_than(before);
	});
});
// clang-format on

DELUGE_SPEC(made_clips_spec, made_clips)
