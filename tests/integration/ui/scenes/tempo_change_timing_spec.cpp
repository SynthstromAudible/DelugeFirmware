/// @file
/// @brief A tempo change while the internal clock plays rescales the gaps to the last and next timer ticks.
///
/// `Song::setTimePerTimerTick` scales each gap by the new samples-per-tick over the old, through a float. A next tick
/// the render has not yet actioned can lie behind the sample timer, so its unsigned gap wraps to nearly 2^32, and a
/// slower tempo scales that past what a `uint32_t` holds. The device's float conversion saturates there; the scaled gap
/// saturates the same way on every target, so the next tick lands one sample behind the timer and is actioned at once.

#include "model/song/song.h"
#include "playback/playback_handler.h"
#include "processing/engines/audio_engine.h"
#include "project/lane_write_scope.h"

#include "support/card_access.h" // before <cppspec.hpp> -- see its @warning
#include "support/song_fixture.h"

#include <cstdint>

#include "support/current_song.h"

#include "cppspec.hpp"
#include "support/spec_main.h"

using namespace deluge::ui::scenes;

namespace {

/// The sample time the tempo changes at.
constexpr uint32_t kNow = 1'000'000;

/// Twenty samples per timer tick, in the transport's 32.32 form.
constexpr uint64_t kTwentySamples = uint64_t{20} << 32;

/// Ten samples per timer tick, in the transport's 32.32 form.
constexpr uint64_t kTenSamples = uint64_t{10} << 32;

} // namespace

// clang-format off
describe tempo_change_timing_spec_body("Song::setTimePerTimerTick while the internal clock plays", $ {

	it("a next tick overdue by 100 samples, slowed to half the tempo, saturates to one sample behind the timer", _ {
		static spec::SongFixture fixture = spec::make_synth_song();
		expect(fixture.song).not_().to_be_null();
		deluge::test::make_current(fixture.song);
		spec::QuietAudio quiet;
		const uint64_t tempo_before = fixture.song->settings().samples_per_timer_tick_big;

		{
			const deluge::project::DefaultWriteScope seed{deluge::project::LaneWrite::Load}; // the song's seed: no step holds it
			fixture.song->setTimePerTimerTick(kTenSamples);
		}
		playbackHandler.setupPlaybackUsingInternalClock({.allow_count_in = false});
		expect(playbackHandler.isInternalClockActive()).to_be_true();

		AudioEngine::audioSampleTimer = kNow;
		playbackHandler.timeLastTimerTickBig = uint64_t{kNow - 300} << 32;
		playbackHandler.timeNextTimerTickBig = uint64_t{kNow - 100} << 32;
		{
			const deluge::project::DefaultWriteScope seed{deluge::project::LaneWrite::Load}; // the song's seed: no step holds it
			fixture.song->setTimePerTimerTick(kTwentySamples);
		}

		// The last tick's gap is in range: 300 samples at twice the length is 600.
		expect(static_cast<uint32_t>(playbackHandler.timeLastTimerTickBig >> 32)).to_equal(kNow - 600);
		// The next tick's gap wraps to 2^32 - 100 and doubles past 2^32: it saturates to 2^32 - 1.
		expect(static_cast<uint32_t>(playbackHandler.timeNextTimerTickBig >> 32)).to_equal(kNow - 1);

		playbackHandler.endPlayback();
		{
			const deluge::project::DefaultWriteScope seed{deluge::project::LaneWrite::Load}; // the song's seed: no step holds it
			fixture.song->setTimePerTimerTick(tempo_before);
		}
	});
});
// clang-format on

DELUGE_SPEC(tempo_change_timing_spec, tempo_change_timing_spec_body)
