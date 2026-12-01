// A clip the model no longer holds waits whole in its song's clip hibernation: re-added under its id, the same object
// comes back; let go of, it is handed to the render to free (its record goes when it is freed).

#include "model/clip/clip_hibernation.h"
#include "model/clip/instrument_clip.h"
#include "model/song/song.h"
#include "processing/engines/audio_engine.h"

#include "support/song_fixture.h"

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
describe clip_hibernation("the clip hibernation: dropped clips kept whole by id", ${
	it("hands a kept clip back by its id, the same object with its length", _ {
		spec::SongFixture f = spec::make_synth_song();
		InstrumentClip* clip = unlisted_clip(f);
		clip->setLoopLength(clip->loopLength() * 2);
		const int32_t length = clip->loopLength();
		const ClipId id{clip->id()};
		deluge::model::ClipHibernation& hibernation = f.song->live.clip_hibernation;
		hibernation.keep(id, clip);
		expect(hibernation.holds(id)).to_equal(true);
		Clip* back = hibernation.take(id);
		expect(back).to_equal(static_cast<Clip*>(clip));
		expect(back->loopLength()).to_equal(length);
		expect(hibernation.holds(id)).to_equal(false);
		expect(hibernation.take(id)).to_be_null();
		f.song->deleteClipObject(back, false, InstrumentRemoval::NONE);
	});

	it("counts a kept clip's memory for the undo budget, and none for an id it does not keep", _ {
		spec::SongFixture f = spec::make_synth_song();
		InstrumentClip* clip = unlisted_clip(f);
		const ClipId id{clip->id()};
		deluge::model::ClipHibernation& hibernation = f.song->live.clip_hibernation;
		expect(hibernation.memory_bytes(id)).to_equal(std::size_t{0});
		hibernation.keep(id, clip);
		expect(hibernation.memory_bytes(id)).to_equal(sizeof(InstrumentClip));
		expect(hibernation.memory_bytes(ClipId{std::to_underlying(id) + 1000})).to_equal(std::size_t{0});
		hibernation.let_go_all(*f.song);
	});

	it("lets go of a kept clip: it is handed to the render to free, and kept no more", _ {
		spec::SongFixture f = spec::make_synth_song();
		InstrumentClip* clip = unlisted_clip(f);
		const ClipId id{clip->id()};
		deluge::model::ClipHibernation& hibernation = f.song->live.clip_hibernation;
		hibernation.keep(id, clip);
		AudioEngine::reclaimRetired();
		const std::size_t pending = AudioEngine::retiredPending();
		hibernation.let_go(*f.song, id);
		expect(hibernation.holds(id)).to_equal(false);
		const std::size_t handed = AudioEngine::retiredPending();
		expect(handed).to_be_greater_than(pending); // the clip, and the params it had parked
		hibernation.let_go(*f.song, id);            // none kept: nothing happens
		expect(AudioEngine::retiredPending()).to_equal(handed);
	});
});
// clang-format on

DELUGE_SPEC(clip_hibernation_spec, clip_hibernation)
