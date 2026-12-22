/// @file
/// @brief The song's settings record is what the person set; the clock plays it, composed with what plays on its own.
///
/// Each leg changes a setting the way the app does and checks the clock and the engine against the record; tempo
/// automation moves the clock alone, leaving the record and the history.

#include "definitions_cxx.hpp"
#include "effects/reverb.h"
#include "model/edits/edit.h"
#include "model/edits/set_param_value.h"
#include "model/edits/setting_edit.h"
#include "model/song/song.h"
#include "playback/clock_timing.h"
#include "playback/playback_handler.h"
#include "processing/engines/audio_engine.h"
#include "project/fraction.h"
#include "project/lane_write_scope.h"
#include "project/param_address.h"

#include "project/song_settings.h"
#include "serialization/value.h"
#include "support/song_fixture.h"

#include <cstdint>
#include <utility>
#include <vector>

#include "support/current_song.h"

#include "host/chains/params.h"
#include "model/action/action_logger.h"

#include "cppspec.hpp"
#include "support/spec_main.h"

using namespace deluge::ui::scenes;
using deluge::playback::ClockTiming;

namespace {

const deluge::project::SongSettings& settings_of(const Song& song) {
	return *song.project.settings.get();
}

/// @return @p clock's fields, in order, to compare by value.
std::vector<int64_t> fields(const ClockTiming& clock) {
	return {static_cast<int64_t>(clock.samples_per_timer_tick_big >> 32),
	        static_cast<int64_t>(clock.samples_per_timer_tick_big & 0xFFFFFFFF),
	        clock.inverse_samples_per_timer_tick,
	        clock.clock_scale,
	        clock.offset_from_bpm,
	        clock.match_adjustment,
	        clock.tempo_from_automation ? 1 : 0,
	        clock.swing_amount,
	        static_cast<int64_t>(clock.swing_interval)};
}

/// @return The clock the playback handler plays, and the one @p song's settings give alone.
std::pair<std::vector<int64_t>, std::vector<int64_t>> clocks_of(const Song& song) {
	return {fields(playbackHandler.clock()), fields(ClockTiming::of(settings_of(song)))};
}

/// How many undo steps the history holds.
int32_t steps() {
	int32_t n = 0;
	for (const Action* step = actionLogger.firstAction[BEFORE]; step != nullptr; step = step->nextAction) {
		++n;
	}
	return n;
}

/// A synth song made current, the history empty.
Song* fresh_song() {
	static spec::SongFixture fixture = spec::make_synth_song();
	deluge::test::make_current(fixture.song);
	actionLogger.deleteAllLogs();
	return fixture.song;
}

/// The master tempo lane set to @p bpm where the song plays, then played as automation plays it.
void play_tempo_lane(Song& song, float bpm) {
	const deluge::project::ParamAddress tempo{.owner = deluge::project::OwnerId::song(),
	                                          .space = deluge::project::ParamSpace::ENGINE,
	                                          .id = deluge::host::chains::param::kTempo};
	deluge::edits::Context ctx{song, song.project};
	deluge::edits::SetParamValue lane{tempo, static_cast<int32_t>(bpm * 100), -1, 0,
	                                  deluge::edits::SetParamValue::Resolve::EXACT};
	(void)deluge::edits::apply(ctx, lane);
	song.updateBPMFromAutomation();
}

} // namespace

// clang-format off
describe song_settings_projection_spec_body("the song's settings record and the clock that plays it", $ {
	it("follows a tempo change", _ {
		Song* song = fresh_song();
		const uint64_t before = settings_of(*song).samples_per_timer_tick_big;
		{
			const deluge::project::DefaultWriteScope seed{deluge::project::LaneWrite::Load}; // the song's seed: no step holds it
			song->setTimePerTimerTick(before + (uint64_t{3} << 32));
		}
		expect(settings_of(*song).samples_per_timer_tick_big).to_equal(before + (uint64_t{3} << 32));
		{
			const auto [have, want] = clocks_of(*song);
			expect(have).to_equal(want);
		}
		{
			const deluge::project::DefaultWriteScope seed{deluge::project::LaneWrite::Load}; // the song's seed: no step holds it
			song->setTimePerTimerTick(before);
		}
	});

	it("follows a swing change", _ {
		Song* song = fresh_song();
		const int8_t before = settings_of(*song).groove.swing_amount;
		playbackHandler.commandEditSwingAmount(before < 40 ? 3 : -3);
		expect(settings_of(*song).groove.swing_amount).to_equal(static_cast<int8_t>(before + (before < 40 ? 3 : -3)));
		{
			const auto [have, want] = clocks_of(*song);
			expect(have).to_equal(want);
		}
		{
			const deluge::project::DefaultWriteScope seed{deluge::project::LaneWrite::Load}; // the song's seed: no step holds it
			song->setSwingAmount(before);
		}
	});

	it("follows a reverb change", _ {
		Song* song = fresh_song();
		const float before = settings_of(*song).reverb.room_size;
		const float to = before < 0.5F ? 0.8F : 0.2F;
		deluge::edits::songSettingFor("reverb/roomSize",
		                              deluge::serialization::Value::make_integer(deluge::project::q31_of(to)));
		expect(deluge::project::q31_of(settings_of(*song).reverb.room_size)).to_equal(deluge::project::q31_of(to));
		expect(deluge::project::q31_of(AudioEngine::reverb.settings().room_size)).to_equal(deluge::project::q31_of(to));
		deluge::edits::songSettingFor("reverb/roomSize",
		                              deluge::serialization::Value::make_integer(deluge::project::q31_of(before)));
	});

	it("follows the clock-out scale", _ {
		Song* song = fresh_song();
		const int32_t before = settings_of(*song).clock_scale;
		playbackHandler.commandEditClockOutScale(1);
		expect(settings_of(*song).clock_scale).to_equal(before - 1);
		{
			const auto [have, want] = clocks_of(*song);
			expect(have).to_equal(want);
		}
		playbackHandler.commandEditClockOutScale(-1);
		expect(settings_of(*song).clock_scale).to_equal(before);
	});

	it("adopts the record of a song made current", _ {
		static spec::SongFixture other = spec::make_synth_song();
		{
			const deluge::project::DefaultWriteScope seed{deluge::project::LaneWrite::Load}; // the song's seed: no step holds it
			other.song->setTimePerTimerTick(uint64_t{41} << 32);
		}
		deluge::test::make_current(other.song);
		{
			const auto [have, want] = clocks_of(*other.song);
			expect(have).to_equal(want);
		}
		expect(playbackHandler.clock().samples_per_timer_tick_big).to_equal(uint64_t{41} << 32);
	});

	it("plays tempo automation without writing the record or the history", _ {
		Song* song = fresh_song();
		const uint64_t set = settings_of(*song).samples_per_timer_tick_big;
		const float bpm = playbackHandler.calculateBPM(song->getTimePerTimerTickFloat());
		const int32_t before = steps();
		play_tempo_lane(*song, bpm + 20.0F);
		expect(playbackHandler.clock().tempo_from_automation).to_be_true();
		expect(playbackHandler.clock().samples_per_timer_tick_big).not_().to_equal(set);
		expect(settings_of(*song).samples_per_timer_tick_big).to_equal(set);
		expect(steps()).to_equal(before);
		playbackHandler.end_automated_tempo();
		{
			const auto [have, want] = clocks_of(*song);
			expect(have).to_equal(want);
		}
	});
});
// clang-format on

DELUGE_SPEC(song_settings_projection_spec, song_settings_projection_spec_body)
