/// @file
/// @brief The song's settings record is what the person set; the clock plays it, composed with what plays on its own.
///
/// Each leg changes a setting the way the app does and checks the clock and the engine against the record; tempo
/// automation moves the clock alone, leaving the record and the history.

#include "app/hosts.h"
#include "definitions_cxx.hpp"
#include "effects/reverb.h"
#include "memory/heaps.h"
#include "model/edits/edit.h"
#include "model/edits/set_param_value.h"
#include "model/edits/set_song_settings.h"
#include "model/edits/setting_edit.h"
#include "model/edits/setting_step.h"
#include "model/note/row_publication.h"
#include "model/project_bridge/topology_bridge.h"
#include "model/song/song.h"
#include "modulation/action/action_type.h"
#include "playback/clock_timing.h"
#include "playback/playback_handler.h"
#include "ports/session_root.h"
#include "processing/engines/audio_engine.h"
#include "project/fraction.h"
#include "project/lane_write_scope.h"
#include "project/param_address.h"
#include "project/while_recording.h"

#include "project/song_settings.h"
#include "support/card_access.h"
#include "support/session_rig.h"
#include "support/session_song.h"
#include "support/song_fixture.h"
#include "ui/scenes/menu/context.h"
#include "ui/scenes/menu/present.h"

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <format>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "support/current_song.h"

#include "host/chains/params.h"
#include "model/action/action_logger.h"

#include "integration/scenarios/drivers/driver.h"

#include "ui/scenes/root_kinds.h"

#include "cppspec.hpp"
#include "support/spec_main.h"

import deluge.serialization.value;

using namespace deluge::ui::scenes;
using deluge::playback::ClockTiming;
namespace ss = deluge::ui::test::session;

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
	deluge::edits::SetParamValue lane{tempo,
	                                  static_cast<int32_t>(bpm * 100),
	                                  deluge::project::WhileRecording::Record,
	                                  -1,
	                                  0,
	                                  deluge::edits::SetParamValue::Resolve::EXACT};
	(void)deluge::edits::apply(ctx, lane);
	song.updateBPMFromAutomation();
}

/// @return What a save of @p song writes; empty when the save fails.
std::string saved_text(Song& song) {
	std::vector<char> buffer(1u << 20);
	const long length = deluge::scenarios::driver::saveSongCapture(song, buffer.data(), buffer.size());
	return length > 0 ? std::string(buffer.data(), static_cast<size_t>(length)) : std::string{};
}

/// @return Where @p a and @p b first differ, with a little of each; none when they are the same.
std::optional<std::string> first_difference(const std::string& a, const std::string& b) {
	const auto [at_a, at_b] = std::ranges::mismatch(a, b);
	if (at_a == a.end() && at_b == b.end()) {
		return std::nullopt;
	}
	const auto from = static_cast<size_t>(at_a - a.begin());
	const size_t start = from > 40 ? from - 40 : 0;
	return std::format("at {}: {} | {}", from, a.substr(start, 80), b.substr(start, 80));
}

/// @return The number @p song saves under @p key, none when its save says none.
std::optional<int64_t> saved_number(Song& song, std::string_view key) {
	const std::string text = saved_text(song);
	for (const std::string& head : {std::format("\"{}\": ", key), std::format("{}=\"", key)}) {
		if (const size_t at = text.find(head); at != std::string::npos) {
			return std::strtoll(text.c_str() + at + head.size(), nullptr, 10);
		}
	}
	return std::nullopt;
}

/// Playback on the external clock, matching its magnitude, fed input ticks at twice the rate the tempo expects.
void feed_double_rate_ticks() {
	playbackHandler.setupPlaybackUsingExternalClock();
	AudioEngine::audioSampleTimer = 1'000'000;
	playbackHandler.inputTick();
	const uint32_t gap = static_cast<uint32_t>(playbackHandler.targetedTimePerInputTick / 2);
	for (int32_t tick = 0; tick < 4; tick++) {
		AudioEngine::audioSampleTimer += gap;
		playbackHandler.inputTick();
	}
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

	it("follows a reverb change from the block that takes its pass's batch", _ {
		Song* song = fresh_song();
		const auto pass_and_take = [song] {
			static_cast<void>(song->live.rows.publish(*song));
			deluge::memory::noteRenderBlock(true);
			song->live.rows.take(*song);
			deluge::memory::noteRenderBlock(false);
		};
		pass_and_take();
		const float before = settings_of(*song).reverb.room_size;
		const float to = before < 0.5F ? 0.8F : 0.2F;
		deluge::edits::songSettingFor("reverb/roomSize",
		                              deluge::serialization::Value::make_integer(deluge::project::q31_of(to)));
		expect(deluge::project::q31_of(settings_of(*song).reverb.room_size)).to_equal(deluge::project::q31_of(to));
		expect(deluge::project::q31_of(AudioEngine::reverb.settings().room_size)).to_equal(deluge::project::q31_of(before));
		pass_and_take();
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

	it("undoes the clock-out scale in one step, the MIDI clock out resynced to the scale back", _ {
		Song* song = fresh_song();
		deluge::app::change_root(deluge::ui::scenes::root_kind::kSession); // a step opens only with a view as the current UI
		spec::QuietAudio quiet;
		const bool clock_out_before = playbackHandler.midiOutClockEnabled;
		playbackHandler.midiOutClockEnabled = true;
		playbackHandler.setupPlaybackUsingInternalClock({.allow_count_in = false});
		const int32_t before = settings_of(*song).clock_scale;
		playbackHandler.commandEditClockOutScale(1);
		expect(settings_of(*song).clock_scale).to_equal(before - 1);
		expect(steps()).to_equal(1);
		expect(playbackHandler.getCurrentInternalTickCount()).to_equal(int64_t{0});
		playbackHandler.lastMIDIClockOutTickDone = 12345; // what only a resync overwrites
		expect(actionLogger.revert(BEFORE, false, false)).to_be_true();
		expect(settings_of(*song).clock_scale).to_equal(before);
		expect(playbackHandler.lastMIDIClockOutTickDone).to_equal(int64_t{0}); // tick 0, at any ratio
		{
			const auto [have, want] = clocks_of(*song);
			expect(have).to_equal(want);
		}
		playbackHandler.endPlayback();
		playbackHandler.midiOutClockEnabled = clock_out_before;
		deluge::app::take_down_uis();
		actionLogger.deleteAllLogs();
	});

	it("lets go of a sync-scaling clip that retires, naming no clip and taking no step", _ {
		ss::Rig rig{ss::SongKind::EightClips};
		Clip* const clip = currentSong->live.clips.session_clips[3];
		{
			const deluge::project::DefaultWriteScope seed{deluge::project::LaneWrite::Load}; // the song's seed: no step holds it
			currentSong->setInputTickScaleClip(clip);
		}
		expect(settings_of(*currentSong).sync_scaling.clip_id).to_equal(std::optional<uint32_t>{clip->id()});
		// No gesture deletes the sync-scaling clip (a clip delete and a track delete refuse it): the song's own delete
		currentSong->removeSessionClip(clip, 3);
		expect(settings_of(*currentSong).sync_scaling.clip_id).to_equal(std::optional<uint32_t>{});
		expect(currentSong->getSyncScalingClip()).to_be_null();
		expect(steps()).to_equal(0);
		{
			const auto [have, want] = clocks_of(*currentSong);
			expect(have).to_equal(want);
		}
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

	it("returns the clock to the set tempo when playback ends under tempo automation", _ {
		Song* song = fresh_song();
		spec::QuietAudio quiet;
		playbackHandler.setupPlaybackUsingInternalClock({.allow_count_in = false});
		const float bpm = playbackHandler.calculateBPM(song->getTimePerTimerTickFloat());
		play_tempo_lane(*song, bpm + 20.0F);
		expect(playbackHandler.clock().tempo_from_automation).to_be_true();
		playbackHandler.endPlayback();
		{
			const auto [have, want] = clocks_of(*song);
			expect(have).to_equal(want);
		}
	});

	it("takes a knob turn under automation into the record, and the automation's next value takes the clock again", _ {
		Song* song = fresh_song();
		deluge::app::change_root(deluge::ui::scenes::root_kind::kSession); // a step opens only with a view as the current UI
		const uint64_t set = settings_of(*song).samples_per_timer_tick_big;
		const float bpm = playbackHandler.calculateBPM(song->getTimePerTimerTickFloat());
		play_tempo_lane(*song, bpm + 20.0F);
		expect(deluge::edits::set_tempo_bpm(*song, bpm + 5.0F,
		                                    {.type = ActionType::TEMPO_CHANGE, .addition = ActionAddition::ALLOWED}))
		    .to_equal(Error::NONE);
		const uint64_t turned = settings_of(*song).samples_per_timer_tick_big;
		expect(turned).not_().to_equal(set);
		{
			const auto [have, want] = clocks_of(*song);
			expect(have).to_equal(want);
		}
		play_tempo_lane(*song, bpm + 30.0F);
		expect(playbackHandler.clock().tempo_from_automation).to_be_true();
		expect(playbackHandler.clock().samples_per_timer_tick_big).not_().to_equal(turned);
		expect(settings_of(*song).samples_per_timer_tick_big).to_equal(turned);
		playbackHandler.end_automated_tempo();
		deluge::app::take_down_uis();
		actionLogger.deleteAllLogs();
		{
			const deluge::project::DefaultWriteScope seed{deluge::project::LaneWrite::Load}; // the song's seed: no step holds it
			song->setTimePerTimerTick(set);
		}
	});

	it("saves the set tempo while tempo automation plays", _ {
		Song* song = fresh_song();
		const uint64_t set = settings_of(*song).samples_per_timer_tick_big;
		const float bpm = playbackHandler.calculateBPM(song->getTimePerTimerTickFloat());
		play_tempo_lane(*song, bpm + 20.0F);
		expect(playbackHandler.clock().samples_per_timer_tick_big).not_().to_equal(set);
		expect(saved_number(*song, "timePerTimerTick")).to_equal(std::optional<int64_t>{static_cast<int64_t>(set >> 32)});
		playbackHandler.end_automated_tempo();
	});

	it("matches an external clock in the clock alone, saving the set scale and keeping the match through a clock-in scale", _ {
		Song* song = fresh_song();
		deluge::app::change_root(deluge::ui::scenes::root_kind::kSession); // a step opens only with a view as the current UI
		spec::QuietAudio quiet;
		const bool matching_before = playbackHandler.tempoMagnitudeMatchingEnabled;
		playbackHandler.tempoMagnitudeMatchingEnabled = true;
		const int32_t scale = settings_of(*song).clock_scale;
		const std::string unmatched = saved_text(*song);
		const int32_t steps_before = steps();
		feed_double_rate_ticks();
		expect(playbackHandler.clock().match_adjustment).to_equal(-1);
		expect(settings_of(*song).clock_scale).to_equal(scale);
		expect(steps()).to_equal(steps_before);
		// A save writes the song as set, its sync levels included: the same as with no match
		expect(first_difference(saved_text(*song), unmatched)).to_equal(std::nullopt);
		{
			// The menus name sync levels by the magnitude the clock plays
			deluge::ui::scenes::menu::MenuContext ctx{};
			ctx.model = &song->project;
			expect(deluge::ui::scenes::menu::input_tick_magnitude(ctx)).to_equal(song->getInputTickMagnitude());
		}
		expect(saved_number(*song, "inputTickMagnitude"))
		    .to_equal(std::optional<int64_t>{settings_of(*song).input_tick_magnitude()});
		playbackHandler.commandEditClockOutScale(1);
		expect(settings_of(*song).clock_scale).to_equal(scale + 1);
		expect(playbackHandler.clock().match_adjustment).to_equal(-1);
		playbackHandler.endPlayback();
		// The next match starts from the scale as set
		playbackHandler.setupPlaybackUsingExternalClock();
		expect(playbackHandler.clock().match_adjustment).to_equal(0);
		playbackHandler.endPlayback();
		playbackHandler.tempoMagnitudeMatchingEnabled = matching_before;
		deluge::app::take_down_uis();
		actionLogger.deleteAllLogs();
		{
			const deluge::project::DefaultWriteScope seed{deluge::project::LaneWrite::Load}; // the song's seed: no step holds it
			deluge::project::SongSettings settings = song->settings();
			settings.clock_scale = scale;
			song->writeSettings(settings);
		}
	});

	it("gives a swapped-in song's record the tempo playing, when the swap keeps it", _ {
		Song* const before = currentSong;
		spec::SongFixture outgoing = spec::make_synth_song();
		spec::SongFixture incoming = spec::make_synth_song();
		{
			const deluge::project::DefaultWriteScope seed{deluge::project::LaneWrite::Load}; // the song's seed: no step holds it
			incoming.song->setTimePerTimerTick(uint64_t{41} << 32);
		}
		deluge::test::make_current(outgoing.song);
		spec::QuietAudio quiet;
		const bool preserve_before = playbackHandler.songSwapShouldPreserveTempo;
		const bool matching_before = playbackHandler.tempoMagnitudeMatchingEnabled;
		playbackHandler.songSwapShouldPreserveTempo = true;
		playbackHandler.tempoMagnitudeMatchingEnabled = false;
		playbackHandler.setupPlaybackUsingInternalClock({.allow_count_in = false});
		const uint64_t playing = playbackHandler.clock().samples_per_timer_tick_big;
		const int32_t difference =
		    settings_of(*incoming.song).clock_scale - playbackHandler.clock().inside_world_tick_magnitude();
		AudioEngine::songSwapAboutToHappen();
		(void)deluge::bridge::publish_incoming(*incoming.song); // as a load publishes it before arming the swap
		preLoadedSong = incoming.song;
		playbackHandler.doSongSwap(true);
		expect(currentSong).to_equal(incoming.song);
		expect(settings_of(*incoming.song).samples_per_timer_tick_big)
		    .to_equal(difference >= 0 ? playing >> difference : playing << -difference);
		{
			const auto [have, want] = clocks_of(*incoming.song);
			expect(have).to_equal(want);
		}
		playbackHandler.endPlayback();
		playbackHandler.songSwapShouldPreserveTempo = preserve_before;
		playbackHandler.tempoMagnitudeMatchingEnabled = matching_before;
		deluge::test::make_current(before);
	});

	it("plays the tempo an undo under automation restores, until the automation's next value takes the clock again", _ {
		Song* song = fresh_song();
		deluge::app::change_root(deluge::ui::scenes::root_kind::kSession); // a step opens only with a view as the current UI
		const uint64_t set = settings_of(*song).samples_per_timer_tick_big;
		const float bpm = playbackHandler.calculateBPM(song->getTimePerTimerTickFloat());
		play_tempo_lane(*song, bpm + 20.0F);
		expect(deluge::edits::set_tempo_bpm(*song, bpm + 5.0F,
		                                    {.type = ActionType::TEMPO_CHANGE, .addition = ActionAddition::ALLOWED}))
		    .to_equal(Error::NONE);
		actionLogger.closeAction(ActionType::TEMPO_CHANGE);
		expect(actionLogger.revert(BEFORE)).to_be_true();
		expect(settings_of(*song).samples_per_timer_tick_big).to_equal(set);
		{
			const auto [have, want] = clocks_of(*song);
			expect(have).to_equal(want);
		}
		play_tempo_lane(*song, bpm + 30.0F);
		expect(playbackHandler.clock().tempo_from_automation).to_be_true();
		expect(playbackHandler.clock().samples_per_timer_tick_big).not_().to_equal(set);
		expect(settings_of(*song).samples_per_timer_tick_big).to_equal(set);
		playbackHandler.end_automated_tempo();
		deluge::app::take_down_uis();
		actionLogger.deleteAllLogs();
	});

	it("keeps the play position on an undo that leaves a set tempo of 1000 BPM or more while automation plays", _ {
		Song* song = fresh_song();
		deluge::app::change_root(deluge::ui::scenes::root_kind::kSession); // a step opens only with a view as the current UI
		spec::QuietAudio quiet;
		const uint64_t set = settings_of(*song).samples_per_timer_tick_big;
		const int8_t swing = settings_of(*song).groove.swing_amount;
		const float bpm = playbackHandler.calculateBPM(song->getTimePerTimerTickFloat());
		{
			const deluge::project::DefaultWriteScope seed{deluge::project::LaneWrite::Load}; // the song's seed
			song->setTimePerTimerTick(static_cast<uint64_t>(static_cast<double>(set) * bpm / 1500.0));
		}
		actionLogger.deleteAllLogs();
		playbackHandler.setupPlaybackUsingInternalClock({.allow_count_in = false});
		play_tempo_lane(*song, 120.0F);
		deluge::edits::Context ctx{*song, song->project};
		deluge::edits::SetSongSettings change{[swing](::Song& each) { each.setSwingAmount(swing + 1); }};
		expect(deluge::edits::apply(ctx, change, deluge::edits::setting_step(deluge::edits::next_setting_run())))
		    .to_equal(Error::NONE);
		expect(steps()).to_equal(1);
		const int64_t started_at = playbackHandler.lastSwungTickActioned;
		playbackHandler.lastSwungTickActioned = started_at + 96; // the play position has moved on
		expect(actionLogger.revert(BEFORE)).to_be_true();
		expect(playbackHandler.lastSwungTickActioned).to_equal(started_at + 96);
		playbackHandler.end_automated_tempo();
		playbackHandler.endPlayback();
		deluge::app::take_down_uis();
		actionLogger.deleteAllLogs();
		{
			const deluge::project::DefaultWriteScope seed{deluge::project::LaneWrite::Load}; // the song's seed
			song->setTimePerTimerTick(set);
		}
	});
});
// clang-format on

DELUGE_SPEC(song_settings_projection_spec, song_settings_projection_spec_body)
