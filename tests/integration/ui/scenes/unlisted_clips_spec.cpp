// A clip the model no longer holds waits whole in its song's unlisted clips: re-added under its id, the same object
// comes back; let go of, it is handed to the render to free (its record goes when it is freed).

#include "definitions_cxx.hpp"
#include "model/clip/instrument_clip.h"
#include "model/clip/unlisted_clips.h"
#include "model/song/song.h"
#include "processing/engines/audio_engine.h"

#include "project/topology/ids.h"
#include "support/song_fixture.h"

#include <cstddef>
#include <cstdint>
#include <utility>

#include "cppspec.hpp"
#include "support/spec_main.h"

using namespace deluge::ui::scenes;
using deluge::project::ClipId;

namespace {

/// A session clip of @p f's song taken out of the session list by hand, as the clips stage takes a dropped clip out.
InstrumentClip* unlisted_clip(spec::SongFixture& f) {
	InstrumentClip* clip = spec::detail::make_session_clip(f.song);
	f.song->live.clips.session_clips.erase(f.song->live.clips.session_clips.begin());
	return clip;
}

} // namespace

// clang-format off
describe unlisted_clips("the unlisted clips: clips the lists do not hold, kept whole by id", ${
	it("hands a kept clip back by its id, the same object with its length", _ {
		spec::SongFixture f = spec::make_synth_song();
		InstrumentClip* clip = unlisted_clip(f);
		clip->setLoopLength(clip->loopLength() * 2);
		const int32_t length = clip->loopLength();
		const ClipId id{clip->id()};
		deluge::model::UnlistedClips& unlisted = f.song->live.unlisted_clips;
		unlisted.keep(id, clip);
		expect(unlisted.holds(id)).to_equal(true);
		const deluge::model::UnlistedClip back_entry = unlisted.take(id);
		Clip* back = back_entry.clip;
		expect(back).to_equal(static_cast<Clip*>(clip));
		expect(back_entry.detached).to_equal(true);
		expect(back->loopLength()).to_equal(length);
		expect(unlisted.holds(id)).to_equal(false);
		expect(unlisted.take(id).clip).to_be_null();
		f.song->deleteClipObject(back, false, InstrumentRemoval::NONE);
	});

	it("counts a kept clip's memory for the undo budget, and none for an id it does not keep", _ {
		spec::SongFixture f = spec::make_synth_song();
		InstrumentClip* clip = unlisted_clip(f);
		const ClipId id{clip->id()};
		deluge::model::UnlistedClips& unlisted = f.song->live.unlisted_clips;
		expect(unlisted.memory_bytes(id)).to_equal(std::size_t{0});
		unlisted.keep(id, clip);
		expect(unlisted.memory_bytes(id)).to_equal(sizeof(InstrumentClip));
		expect(unlisted.memory_bytes(ClipId{std::to_underlying(id) + 1000})).to_equal(std::size_t{0});
		unlisted.let_go_all(*f.song);
	});

	it("lets go of a kept clip: it is handed to the render to free, and kept no more", _ {
		spec::SongFixture f = spec::make_synth_song();
		InstrumentClip* clip = unlisted_clip(f);
		const ClipId id{clip->id()};
		deluge::model::UnlistedClips& unlisted = f.song->live.unlisted_clips;
		unlisted.keep(id, clip);
		AudioEngine::reclaimRetired();
		const std::size_t pending = AudioEngine::retiredPending();
		unlisted.let_go(*f.song, id);
		expect(unlisted.holds(id)).to_equal(false);
		const std::size_t handed = AudioEngine::retiredPending();
		expect(handed).to_be_greater_than(pending); // the clip, and the params it had parked
		unlisted.let_go(*f.song, id);            // none kept: nothing happens
		expect(AudioEngine::retiredPending()).to_equal(handed);
	});

	it("keeps a made clip, still on its output, and hands it back marked not detached", _ {
		spec::SongFixture f = spec::make_synth_song();
		InstrumentClip* clip = unlisted_clip(f);
		const ClipId id{clip->id()};
		deluge::model::UnlistedClips& unlisted = f.song->live.unlisted_clips;
		unlisted.keep_made(id, clip);
		expect(unlisted.holds(id)).to_equal(true);
		const deluge::model::UnlistedClip back = unlisted.take(id);
		expect(back.clip).to_equal(static_cast<Clip*>(clip));
		expect(back.detached).to_equal(false);
		f.song->deleteClipObject(back.clip, false, InstrumentRemoval::NONE);
	});
});
// clang-format on

DELUGE_SPEC(unlisted_clips_spec, unlisted_clips)
