/// @file
/// @brief A run of tempo taps ends 1100 ms after its last tap, by playback's own deadline: no UI timer is armed or
///        run, and the routine alone ends it.

#include "playback/playback_handler.h"
#include "processing/engines/audio_engine.h"

#include "project/lane_write_scope.h"
#include "support/current_song.h"
#include "support/song_fixture.h"

#include <cstdint>

#include "cppspec.hpp"
#include "support/spec_main.h"

namespace {

/// The sample time the first tap is made at.
constexpr uint32_t kFirstTap = 10 * 44100;

/// Samples per millisecond on the UI timer's clock.
constexpr uint32_t kSamplesPerMs = 44;

/// @brief A song to tap against, any run of taps from an earlier example ended, the clock at @ref kFirstTap. The
///        alternative tap behaviour is used throughout: it sets no tempo for the first taps.
void reset() {
	static deluge::ui::scenes::spec::SongFixture fixture = deluge::ui::scenes::spec::make_synth_song();
	deluge::test::make_current(fixture.song);
	AudioEngine::audioSampleTimer += 5000 * kSamplesPerMs;
	playbackHandler.slowRoutine();
	AudioEngine::audioSampleTimer = kFirstTap;
}

/// @brief Move the sample clock to @p ms after the first tap and run the routine, as the loop's job does.
void run_routine_at(uint32_t ms) {
	AudioEngine::audioSampleTimer = kFirstTap + ms * kSamplesPerMs;
	playbackHandler.slowRoutine();
}

/// @return Whether a run of taps is in progress, as an int for the matcher.
int32_t tapping() {
	return static_cast<int32_t>(playbackHandler.tapping());
}
} // namespace

// clang-format off
describe tap_tempo_run("a run of tempo taps", $ {
	it("is not in progress before a tap", _ {
		reset();
		expect(tapping()).to_equal(0);
	});

	it("is in progress after a tap", _ {
		reset();
		playbackHandler.tapTempoButtonPress(false);
		expect(tapping()).to_equal(1);
	});

	it("is still in progress just before 1100 ms have passed since the tap", _ {
		reset();
		playbackHandler.tapTempoButtonPress(false);
		run_routine_at(1099);
		expect(tapping()).to_equal(1);
	});

	it("ends 1100 ms after the tap, when the routine runs", _ {
		reset();
		playbackHandler.tapTempoButtonPress(false);
		run_routine_at(1100);
		expect(tapping()).to_equal(0);
	});

	it("ends only when the routine runs", _ {
		reset();
		playbackHandler.tapTempoButtonPress(false);
		AudioEngine::audioSampleTimer = kFirstTap + 5000 * kSamplesPerMs;
		expect(tapping()).to_equal(1);
		playbackHandler.slowRoutine();
		expect(tapping()).to_equal(0);
	});

	it("ends 1100 ms after the last tap, not the first", _ {
		reset();
		playbackHandler.tapTempoButtonPress(false);
		AudioEngine::audioSampleTimer = kFirstTap + 1000 * kSamplesPerMs;
		playbackHandler.tapTempoButtonPress(false);
		run_routine_at(1500);
		expect(tapping()).to_equal(1);
		run_routine_at(2099);
		expect(tapping()).to_equal(1);
		run_routine_at(2100);
		expect(tapping()).to_equal(0);
	});

	it("counts a tap on a later sample and not a second tap on the sample of the last", _ {
		reset();
		playbackHandler.tapTempoButtonPress(true);
		playbackHandler.tapTempoButtonPress(true);
		expect(static_cast<int32_t>(playbackHandler.tap_presses())).to_equal(1);
		AudioEngine::audioSampleTimer += 100 * kSamplesPerMs;
		playbackHandler.tapTempoButtonPress(true);
		expect(static_cast<int32_t>(playbackHandler.tap_presses())).to_equal(2);
	});

	it("keeps the song's tempo a number the clock can divide by after two taps on one sample", _ {
		reset();
		{
			const deluge::project::DefaultWriteScope seed{deluge::project::LaneWrite::Load}; // the spec's seed
			currentSong->setTimePerTimerTick(uint64_t{5000} << 32);
		}
		playbackHandler.tapTempoButtonPress(true);
		playbackHandler.tapTempoButtonPress(true);
		const bool divisible = playbackHandler.clock().inverse_samples_per_timer_tick != 0;
		expect(static_cast<int32_t>(divisible)).to_equal(1);
	});

	it("starts a run that ends 1100 ms after its tap once an earlier run has ended", _ {
		reset();
		playbackHandler.tapTempoButtonPress(false);
		run_routine_at(1100);
		AudioEngine::audioSampleTimer = kFirstTap + 3000 * kSamplesPerMs;
		playbackHandler.tapTempoButtonPress(false);
		expect(tapping()).to_equal(1);
		run_routine_at(4099);
		expect(tapping()).to_equal(1);
		run_routine_at(4100);
		expect(tapping()).to_equal(0);
	});
});
// clang-format on

DELUGE_SPEC(tap_tempo_spec, tap_tempo_run)
