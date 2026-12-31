/*
 * Copyright © 2026 Synthstrom Audible Limited
 *
 * This file is part of The Synthstrom Audible Deluge Firmware.
 *
 * The Synthstrom Audible Deluge Firmware is free software: you can redistribute it and/or modify it under the
 * terms of the GNU General Public License as published by the Free Software Foundation,
 * either version 3 of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY;
 * without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along with this program.
 * If not, see <https://www.gnu.org/licenses/>.
 */

// The driver is in every device build's SDRAM sources (sdram_sources.txt), and is code only in a stream-bench image.
#if DELUGE_STREAM_BENCH

#include "bench/stream_bench.h"
#include "libdeluge/trace.h"
#include "processing/engines/render_stats.h"

#include "definitions_cxx.hpp"
#include "deluge_storage_resource.h"
#include "harness/streaming_underrun.h"
#include "libdeluge/control_surface.h"
#include "libdeluge/streaming_loader.h"
#include "libdeluge/timed_output.h"
#include "model/song/song.h"
#include "playback/playback_handler.h"
#include "processing/engines/audio_engine.h"
#include "runtime/app_loop.h"
#include "storage/load/song_loader.h"
#include "storage/storage_manager.h"

import std.compat;
import deluge.base.log;
import deluge.base.site;

using deluge::storage::load::songLoader;
using deluge::storage::load::SongLoadOutcome;

namespace deluge::bench {

namespace {

using namespace deluge::log::literals;
using deluge::site::capped;
using runtime::appLoop;

/// The stream bench's events, which tools/stream_bench.py and tools/audio_timing.py read (tools/device_events.py).
using sb_log = deluge::log::Channel<"stream_bench", deluge::log::Level::Info>;

/// @p v as a 32-bit field: every count and time the bench reports fits 32 bits.
constexpr uint32_t u32(auto v) {
	return static_cast<uint32_t>(v);
}

static_assert(render_stats::kCompiled, "the stream bench reads the render stats: build it at DELUGE_LOG_FLOOR=trace");

/// The render stats one phase took, as the bench reports them.
struct RenderTotals {
	uint64_t voice_render;
	uint64_t sound_patch;
	uint64_t voice_note_on;
	uint32_t voice_blocks;
	uint32_t sound_blocks;
	uint32_t note_ons;
	uint32_t culled_voices;                       ///< Voices the CPU cull released, terminated or killed.
	int32_t direness_max;                         ///< The highest CPU direness the render reached.
	std::array<uint64_t, 4> voice_render_by_kind; ///< voice_render's cycles, split by voice kind.
	std::array<uint64_t, 4> voice_frames_by_kind; ///< Voice-frames rendered (voices × window frames), by kind.
	uint32_t stolen_voices;                       ///< Voices a note-on over budget stole.
	uint64_t players;                             ///< Cycles in the players' block work (players::playBlock).
};

/// @brief The phase's totals from the stats @p t took.
RenderTotals totals(const render_stats::Taken& t) {
	RenderTotals r{};
	for (size_t k = 0; k < t.voice_render.size(); ++k) {
		r.voice_render += t.voice_render[k].sum;
		r.voice_blocks += t.voice_render[k].count;
		r.voice_render_by_kind[k] = t.voice_render[k].sum;
		r.voice_frames_by_kind[k] = t.voice_frames[k].sum;
	}
	r.sound_patch = t.sound_patch.sum;
	r.sound_blocks = t.sound_patch.count;
	r.voice_note_on = t.note_on.sum;
	r.note_ons = t.note_on.count;
	r.culled_voices = u32(t.culled.sum);
	r.direness_max = static_cast<int32_t>(t.direness.max);
	r.stolen_voices = t.stolen.count;
	r.players = t.players.sum;
	return r;
}

/// A phase's, metric's or load phase's name as an event field.
constexpr auto name(const char* text) {
	return capped<24>(text);
}
using runtime::Micros;
using runtime::nowUs;

constexpr Micros kTick = 50'000;
constexpr Micros kSettle = 3'000'000;
constexpr Micros kIdle = 5'000'000;
constexpr Micros kSteady = 30'000'000;
/// How long the load-while-playing phase runs on once the second song's load is armed or done: the rest of its samples
/// load meanwhile.
constexpr Micros kAfterLoad = 15'000'000;
/// The longest any one stage may wait before the run gives up on it.
constexpr Micros kStageTimeout = 60'000'000;
/// The app-loop jobs reported per phase, slowest first.
constexpr size_t kJobsReported = 6;

enum class Stage : uint8_t {
	Settle,
	OpenFirst,
	LoadingFirst,
	Idle,
	Steady,
	OpenSecond,
	LoadingSecond,
	AfterLoad,
	Report,
	Done,
};

struct Bench {
	Stage stage = Stage::Settle;
	Stage after_report = Stage::Done;
	Micros stage_start = 0;
	Micros phase_start = 0;
	const char* phase = "";
	bool load_done = false;
	RenderTotals render{}; ///< The phase's cycles in voice renders, voice patching and sound patching.
	bool load_ok = false;
	const char* load_path = ""; ///< the song openLoad() named
	int32_t failures = 0;
	// The phase being reported, captured when it ended, and the next line of it to print.
	DelugeFillTrace trace{};
	DelugeResourceStats resource{};
	uint64_t underrun_wait = 0;
	uint64_t underrun_unassign = 0;
	Micros phase_us = 0;
	size_t line = 0;
	uint64_t underrun_wait_base = 0;
	uint64_t underrun_unassign_base = 0;
	DelugeOutStats output_base{}; ///< The timed output service's counts at the phase's start.
	DelugeOutStats output{};      ///< Its counts over the phase.
};

Bench g;

void enter(Stage stage) {
	g.stage = stage;
	g.stage_start = nowUs();
}

bool stageTimedOut(const char* what) {
	if (nowUs() - g.stage_start < kStageTimeout) {
		return false;
	}
	sb_log::error("STREAM-BENCH-FAIL {what}"_f, what);
	g.failures++;
	enter(Stage::Report);
	g.after_report = Stage::Done;
	g.line = 1'000; // nothing of a phase to report
	return true;
}

uint64_t underrunWaits() {
	return deluge_sim_underrun_wait_count();
}
uint64_t underrunUnassigns() {
	return deluge_sim_underrun_unassign_count();
}

/// The timed output service's fire counts since @p base (they wrap, so the differences are taken unsigned).
DelugeOutStats outputSince(const DelugeOutStats& base) {
	DelugeOutStats now{};
	deluge_out_stats(&now);
	return {
	    .fires = now.fires - base.fires,
	    .timer_fires = now.timer_fires - base.timer_fires,
	    .fires_idle = now.fires_idle - base.fires_idle,
	    .retries_cv = now.retries_cv - base.retries_cv,
	    .retries_gate = now.retries_gate - base.retries_gate,
	    .retries_din = now.retries_din - base.retries_din,
	    .retries_computer = now.retries_computer - base.retries_computer,
	    .retries_computer_full = now.retries_computer_full - base.retries_computer_full,
	    .retries_hosted = now.retries_hosted - base.retries_hosted,
	};
}

/// Starts a measured phase: zeroes every counter it reports.
void beginPhase(const char* phase) {
	g.phase = phase;
	g.phase_start = nowUs();
	deluge_fill_trace_reset();
	if (DelugeResource* mgr = deluge_streaming_resource_manager(); mgr != nullptr) {
		deluge_resource_stats_reset(mgr);
	}
	appLoop.resetStats();
	g.underrun_wait_base = underrunWaits();
	g.underrun_unassign_base = underrunUnassigns();
	deluge_out_stats(&g.output_base);
	// The bench takes the render stats per phase: the heartbeat must not take them between.
	deluge_stats_set_reporting(false);
	std::ignore = render_stats::take();
	// The platform's stats (on `audio_timing`, at trace in a bench run) are reported, not taken: what they gathered
	// since the last phase goes out before its start, and tools/audio_timing.py reads only what follows.
	deluge_stats_report_now();
	sb_log::info("STREAM-BENCH-PHASE-START phase={phase}"_f, name(phase));
}

/// Ends the measured phase: captures its counters, then reports them a line per tick and goes on to @p next.
void endPhase(Stage next) {
	g.phase_us = nowUs() - g.phase_start;
	deluge_fill_trace_snapshot(&g.trace);
	g.resource = {};
	if (DelugeResource* mgr = deluge_streaming_resource_manager(); mgr != nullptr) {
		deluge_resource_stats(mgr, &g.resource);
	}
	g.underrun_wait = underrunWaits() - g.underrun_wait_base;
	g.underrun_unassign = underrunUnassigns() - g.underrun_unassign_base;
	g.render = totals(render_stats::take());
	g.output = outputSince(g.output_base);
	// After the render stats' take, so it reports only the platform's: the phase's, before its STREAM-BENCH-PHASE.
	deluge_stats_report_now();
	g.line = 0;
	g.after_report = next;
	enter(Stage::Report);
}

void printHist(const char* metric, const char* unit, uint64_t n, uint64_t total, uint64_t max, const uint32_t* buckets,
               size_t num_buckets) {
	sb_log::info("STREAM-BENCH-HIST phase={phase} metric={metric} unit={unit} n={n} mean={mean} max={max}"_f,
	             name(g.phase), name(metric), capped<8>(unit), u32(n), u32(n != 0 ? total / n : 0), u32(max));
	// Each bucket that counted anything, as an event of its own: the empty ones are left out.
	for (size_t i = 0; i < num_buckets; i++) {
		if (buckets[i] != 0) {
			sb_log::info("STREAM-BENCH-BUCKET phase={phase} metric={metric} i={i} count={count}"_f, name(g.phase),
			             name(metric), u32(i), buckets[i]);
		}
	}
}

void printTraceHist(const char* metric, const DelugeFillTraceHist& h) {
	printHist(metric, "us", h.n, h.total_us, h.max_us, h.buckets, DELUGE_FILL_TRACE_BUCKETS);
}

/// Prints the phase's slowest app-loop jobs, slowest first.
void printJobs() {
	std::array<runtime::JobStats, runtime::Loop::kMaxJobs> jobs{};
	const size_t count = std::min(appLoop.size(), jobs.size());
	for (size_t id = 0; id < count; id++) {
		jobs[id] = appLoop.stats(static_cast<runtime::JobId>(id));
	}
	std::sort(jobs.begin(), jobs.begin() + count,
	          [](const runtime::JobStats& a, const runtime::JobStats& b) { return a.maxRun > b.maxRun; });
	for (size_t i = 0; i < std::min(count, kJobsReported); i++) {
		sb_log::info("STREAM-BENCH-JOB phase={phase} name={name} max_us={max_us} runs={runs}"_f, name(g.phase),
		             capped<40>(jobs[i].name != nullptr ? jobs[i].name : "?"), u32(jobs[i].maxRun), u32(jobs[i].runs));
	}
}

/// Prints the next line of the phase being reported; returns false once it is all out.
bool printReportLine() {
	const DelugeFillTrace& t = g.trace;
	const DelugeResourceStats& r = g.resource;
	switch (g.line++) {
	case 0:
		sb_log::info("STREAM-BENCH-PHASE phase={phase} ms={ms} underrun_wait={underrun_wait} "
		             "underrun_unassign={underrun_unassign} depth_mean_x100={depth_mean_x100} depth_max={depth_max}"_f,
		             name(g.phase), u32(g.phase_us / 1000), u32(g.underrun_wait), u32(g.underrun_unassign),
		             u32(r.loader_depth_polls != 0 ? (r.loader_depth_total * 100) / r.loader_depth_polls : 0),
		             u32(r.loader_depth_max));
		return true;
	case 1:
		printHist("queue_wait", "frames", r.queue_wait_samples, r.queue_wait_total, r.queue_wait_max,
		          r.queue_wait_buckets, DELUGE_RESOURCE_LATENCY_BUCKETS);
		return true;
	case 2:
		printHist("fill", "frames", r.fill_samples, r.fill_total, r.fill_max, r.fill_buckets,
		          DELUGE_RESOURCE_LATENCY_BUCKETS);
		return true;
	case 3:
		printTraceHist("wake", t.wake);
		return true;
	case 4:
		printTraceHist("fs_wait", t.fs_wait);
		return true;
	case 5:
		printTraceHist("read", t.read);
		return true;
	case 6:
		printTraceHist("finish", t.finish);
		return true;
	case 7:
		printTraceHist("gap", t.gap);
		return true;
	case 8:
		printTraceHist("pop", t.pop);
		return true;
	case 9:
		printTraceHist("begin", t.begin);
		return true;
	case 10:
		printTraceHist("interaction_fs_wait", t.interaction_fs_wait);
		return true;
	case 11:
		printTraceHist("interaction_fs_hold", t.interaction_fs_hold);
		return true;
	case 12:
		printTraceHist("read_meta", t.read_meta);
		return true;
	case 13:
		printTraceHist("read_data", t.read_data);
		return true;
	case 14:
		sb_log::info("STREAM-BENCH-CARD phase={phase} meta_sectors={meta_sectors} data_calls={data_calls} "
		             "data_sectors={data_sectors}"_f,
		             name(g.phase), u32(t.read_meta_sectors), u32(t.read_data_calls), u32(t.read_data_sectors));
		sb_log::info("STREAM-BENCH-LOADER phase={phase} requests={requests} request_ms={request_ms} "
		             "request_max_ms={request_max_ms} open_hits={open_hits} open_hit_ms={open_hit_ms} "
		             "open_misses={open_misses} open_miss_ms={open_miss_ms} reads={reads} read_ms={read_ms} "
		             "other_ms={other_ms}"_f,
		             name(g.phase), u32(t.loader_requests), u32(t.loader_request_us / 1000),
		             u32(t.loader_request_max_us / 1000), u32(t.loader_open_hits), u32(t.loader_open_hit_us / 1000),
		             u32(t.loader_open_misses), u32(t.loader_open_miss_us / 1000), u32(t.loader_reads),
		             u32(t.loader_read_us / 1000), u32(t.loader_other_us / 1000));
		sb_log::info("STREAM-BENCH-LOADER-CARD phase={phase} open_card_reads={open_card_reads} "
		             "open_card_sectors={open_card_sectors}"_f,
		             name(g.phase), u32(t.loader_open_card_reads), u32(t.loader_open_card_sectors));
		return true;
	case 15:
		sb_log::info("STREAM-BENCH-SCANS phase={phase} resident_calls={resident_calls} resident_slots={resident_slots} "
		             "ptr_calls={ptr_calls} ptr_slots={ptr_slots} free_calls={free_calls} free_slots={free_slots} "
		             "evict_calls={evict_calls} evict_slots={evict_slots}"_f,
		             name(g.phase), u32(r.scan_resident_calls), u32(r.scan_resident_slots), u32(r.scan_ptr_calls),
		             u32(r.scan_ptr_slots), u32(r.scan_free_calls), u32(r.scan_free_slots), u32(r.scan_evict_calls),
		             u32(r.scan_evict_slots));
		return true;
	case 16:
		sb_log::info("STREAM-BENCH-HOLD phase={phase} longest_ms={longest_ms} file={file} line={line}"_f, name(g.phase),
		             u32(t.longest_fs_hold_us / 1000), capped<48>(t.longest_fs_hold_file), u32(t.longest_fs_hold_line));
		return true;
	case 17:
		sb_log::info("STREAM-BENCH-FS phase={phase} long_waits_interaction={long_waits_interaction} "
		             "long_waits_storage={long_waits_storage} long_waits_audio={long_waits_audio} "
		             "max_us_interaction={max_us_interaction} max_us_storage={max_us_storage} "
		             "max_us_audio={max_us_audio}"_f,
		             name(g.phase), u32(t.long_fs_waits_by_tier[0]), u32(t.long_fs_waits_by_tier[1]),
		             u32(t.long_fs_waits_by_tier[2]), u32(t.long_fs_wait_max_by_tier[0]),
		             u32(t.long_fs_wait_max_by_tier[1]), u32(t.long_fs_wait_max_by_tier[2]));
		return true;
	case 18:
		printJobs();
		return true;
	case 19:
		sb_log::info("STREAM-BENCH-RENDER phase={phase} voice_render_kcyc={voice_render_kcyc} "
		             "sound_patch_kcyc={sound_patch_kcyc} voice_note_on_kcyc={voice_note_on_kcyc} "
		             "voice_blocks={voice_blocks} sound_blocks={sound_blocks} note_ons={note_ons} "
		             "culled_voices={culled_voices} direness_max={direness_max} stolen_voices={stolen_voices} "
		             "players_kcyc={players_kcyc}"_f,
		             name(g.phase), u32(g.render.voice_render / 1000), u32(g.render.sound_patch / 1000),
		             u32(g.render.voice_note_on / 1000), u32(g.render.voice_blocks), u32(g.render.sound_blocks),
		             u32(g.render.note_ons), u32(g.render.culled_voices), static_cast<int32_t>(g.render.direness_max),
		             u32(g.render.stolen_voices), u32(g.render.players / 1000));
		return true;
	case 20: {
		const auto& r = g.render;
		auto perBlock = [&](size_t k) -> uint32_t {
			return r.voice_frames_by_kind[k] == 0 ? 0
			                                      : u32(r.voice_render_by_kind[k] * 128 / r.voice_frames_by_kind[k]);
		};
		sb_log::info("STREAM-BENCH-VOICEKIND phase={phase} osc_cpb={osc_cpb} sample_cpb={sample_cpb} fm_cpb={fm_cpb} "
		             "ringmod_cpb={ringmod_cpb} osc_vf={osc_vf} sample_vf={sample_vf} fm_vf={fm_vf} "
		             "ringmod_vf={ringmod_vf} note_on_cyc={note_on_cyc}"_f,
		             name(g.phase), perBlock(0), perBlock(1), perBlock(2), perBlock(3), u32(r.voice_frames_by_kind[0]),
		             u32(r.voice_frames_by_kind[1]), u32(r.voice_frames_by_kind[2]), u32(r.voice_frames_by_kind[3]),
		             u32(r.note_ons == 0 ? 0 : r.voice_note_on / r.note_ons));
		return true;
	}
	case 21: {
		const auto& o = g.output;
		sb_log::info("STREAM-BENCH-OUTPUT phase={phase} fires={fires} fires_per_s={fires_per_s} "
		             "timer_fires={timer_fires} fires_idle={fires_idle} retries_cv={retries_cv} "
		             "retries_gate={retries_gate} retries_din={retries_din} retries_computer={retries_computer} "
		             "retries_computer_full={retries_computer_full} retries_hosted={retries_hosted}"_f,
		             name(g.phase), o.fires, u32(g.phase_us == 0 ? 0 : uint64_t{o.fires} * 1'000'000 / g.phase_us),
		             o.timer_fires, o.fires_idle, o.retries_cv, o.retries_gate, o.retries_din, o.retries_computer,
		             o.retries_computer_full, o.retries_hosted);
		return true;
	}
	default:
		return false;
	}
}

/// Mirrors SongLoader::LoadPhase.
constexpr std::array<const char*, 9> kLoadPhaseNames{"none",   "stage",  "begin",     "essential", "arm",
                                                     "finish", "settle", "await_arm", "list"};

/// One load phase's steps: how many, their total time, and the span from the first's start to the last's end.
struct LoadPhaseTime {
	uint32_t steps;
	uint64_t step_us;
	Micros first;
	Micros last;
};
std::array<LoadPhaseTime, kLoadPhaseNames.size()> g_loadPhases{};

/// Prints each phase the load so far stepped through, then starts the count again.
void printLoadPhases() {
	for (size_t i = 0; i < g_loadPhases.size(); i++) {
		const LoadPhaseTime& t = g_loadPhases[i];
		if (t.steps != 0) {
			sb_log::info("STREAM-BENCH-LOADPHASE phase={phase} steps={steps} step_ms={step_ms} span_ms={span_ms}"_f,
			             name(kLoadPhaseNames[i]), u32(t.steps), u32(t.step_us / 1000), u32((t.last - t.first) / 1000));
		}
	}
	g_loadPhases = {};
}

/// The name a song loaded from @p path takes: its file name without the extension.
std::string_view expectedName(std::string_view path) {
	if (size_t slash = path.rfind('/'); slash != std::string_view::npos) {
		path.remove_prefix(slash + 1);
	}
	if (size_t dot = path.rfind('.'); dot != std::string_view::npos) {
		path.remove_suffix(path.size() - dot);
	}
	return path;
}

/// Reports the load that just finished, and fails the run unless it loaded the song at @p path.
void reportLoaded(const char* path) {
	const char* got = currentSong->project.metadata.name.c_str();
	sb_log::info("STREAM-BENCH-LOADED song={song} ok={ok}"_f, capped<64>(got), g.load_ok);
	if (!g.load_ok) {
		sb_log::error("STREAM-BENCH-FAIL the load of {asked} did not finish"_f, capped<56>(path));
		g.failures++;
	}
	else if (expectedName(path) != std::string_view{got}) {
		sb_log::error("STREAM-BENCH-FAIL asked for {asked}, the browser loaded {got}"_f, capped<56>(path),
		              capped<56>(got));
		g.failures++;
	}
}

void openLoad(const char* path) {
	g_loadPhases = {};
	g.load_done = false;
	g.load_ok = false;
	// Gives the current song a name with the extension, as a completed load never does, so a load that gives up
	// cannot leave a song behind whose name matches.
	currentSong->setSongFullPath(path);
	g.load_path = path;
}

/// Begins the load of the song @ref openLoad named; returns whether it has begun.
bool beginLoadWhenListed() {
	songLoader.beginLoad(g.load_path, [](SongLoadOutcome outcome) {
		g.load_ok = outcome == SongLoadOutcome::Loaded;
		g.load_done = true;
	});
	return true;
}

void step() {
	switch (g.stage) {
	case Stage::Settle:
		if (isCardReady() && !songLoader.loadInFlight() && nowUs() >= kSettle) {
			sb_log::info("STREAM-BENCH-BEGIN first={first} second={second}"_f, capped<56>(DELUGE_STREAM_BENCH_SONG_A),
			             capped<56>(DELUGE_STREAM_BENCH_SONG_B));
			openLoad(DELUGE_STREAM_BENCH_SONG_A);
			enter(Stage::OpenFirst);
		}
		return;
	case Stage::OpenFirst:
		if (beginLoadWhenListed()) {
			enter(Stage::LoadingFirst);
		}
		else {
			stageTimedOut("the first song's listing never finished");
		}
		return;
	case Stage::LoadingFirst:
		if (!g.load_done) {
			stageTimedOut("the first song's load never finished");
			return;
		}
		reportLoaded(DELUGE_STREAM_BENCH_SONG_A);
		printLoadPhases();
		beginPhase("idle");
		enter(Stage::Idle);
		return;
	case Stage::Idle:
		if (nowUs() - g.stage_start >= kIdle) {
			endPhase(Stage::Steady);
		}
		return;
	case Stage::Steady:
		if (g.phase != std::string_view{"steady"}) {
			beginPhase("steady");
			playbackHandler.playButtonPressed(kInternalButtonPressLatency);
			g.stage_start = nowUs();
			return;
		}
		if (!playbackHandler.isEitherClockActive()) {
			sb_log::error("STREAM-BENCH-FAIL playback stopped during the steady phase"_f);
			g.failures++;
		}
		if (nowUs() - g.stage_start >= kSteady) {
			endPhase(Stage::OpenSecond);
		}
		return;
	case Stage::OpenSecond:
		if (g.phase != std::string_view{"load-while-playing"}) {
			beginPhase("load-while-playing");
			openLoad(DELUGE_STREAM_BENCH_SONG_B);
			g.stage_start = nowUs();
			return;
		}
		if (beginLoadWhenListed()) {
			enter(Stage::LoadingSecond);
		}
		else {
			stageTimedOut("the second song's listing never finished");
		}
		return;
	case Stage::LoadingSecond:
		// While playing, a load that has its essential samples arms a song swap for the end of the current loop and
		// loads the rest meanwhile; it completes only once the swap happens. The arm is the end of the load proper.
		if (songLoader.arm_state() == deluge::base::notify::ArmState::Armed) {
			sb_log::info("STREAM-BENCH-ARMED ms={ms} arm_publish_us={arm_publish_us} arm_publishes={arm_publishes}"_f,
			             u32((nowUs() - g.stage_start) / 1000), u32(songLoader.armPublishUs()),
			             u32(songLoader.armPublishes()));
			printLoadPhases();
			enter(Stage::AfterLoad);
			return;
		}
		if (!g.load_done) {
			stageTimedOut("the second song's load never armed or finished");
			return;
		}
		reportLoaded(DELUGE_STREAM_BENCH_SONG_B);
		enter(Stage::AfterLoad);
		return;
	case Stage::AfterLoad:
		if (nowUs() - g.stage_start >= kAfterLoad) {
			endPhase(Stage::Done);
		}
		return;
	case Stage::Report:
		if (!printReportLine()) {
			if (g.after_report == Stage::Done) {
				if (playbackHandler.isEitherClockActive()) {
					playbackHandler.playButtonPressed(kInternalButtonPressLatency);
				}
				sb_log::info("STREAM-BENCH-DONE failures={failures}"_f, u32(g.failures));
			}
			enter(g.after_report);
		}
		return;
	case Stage::Done:
		return;
	}
}

} // namespace

void noteLoadStage(uint64_t parse_us) {
	sb_log::info("LOAD-STAGE parse_ms={parse_ms}"_f, u32(parse_us / 1000));
}

void noteLoadBegin(uint64_t teardown_us, uint64_t construct_us, uint64_t read_us, uint64_t claim_us) {
	sb_log::info("LOAD-BEGIN teardown_ms={teardown_ms} construct_ms={construct_ms} read_ms={read_ms} "
	             "claim_ms={claim_ms}"_f,
	             u32(teardown_us / 1000), u32(construct_us / 1000), u32(read_us / 1000), u32(claim_us / 1000));
}

void noteLoadStep(int phase, uint64_t us, int32_t bound, int32_t empty, int32_t in_flight) {
	if (phase >= 0 && static_cast<size_t>(phase) < g_loadPhases.size()) {
		LoadPhaseTime& t = g_loadPhases[phase];
		Micros now = nowUs();
		if (t.steps == 0) {
			t.first = now - us;
		}
		t.steps++;
		t.step_us += us;
		t.last = now;
	}
	if (us < 50'000) {
		return;
	}
	const char* phase_name =
	    phase >= 0 && static_cast<size_t>(phase) < kLoadPhaseNames.size() ? kLoadPhaseNames[phase] : "?";
	sb_log::info("STREAM-BENCH-LOADSTEP phase={phase} ms={ms} bound={bound} empty={empty} in_flight={in_flight}"_f,
	             name(phase_name), u32(us / 1000), bound, empty, in_flight);
}

namespace {
std::array<uint64_t, static_cast<size_t>(WalkPart::Count)> g_walkParts{};
} // namespace

void noteWalkPart(WalkPart part, uint64_t us) {
	g_walkParts[static_cast<size_t>(part)] += us;
}

void noteWalkEnd(uint64_t us, int32_t demands) {
	if (us >= 20'000) {
		sb_log::info("STREAM-BENCH-WALK ms={ms} demands={demands} in_flight_acquire_ms={in_flight_acquire_ms} "
		             "candidates_key_ms={candidates_key_ms} collect_ms={collect_ms}"_f,
		             u32(us / 1000), demands, u32(g_walkParts[0] / 1000), u32(g_walkParts[1] / 1000),
		             u32(g_walkParts[2] / 1000));
	}
	g_walkParts.fill(0);
}

void noteRelease(int32_t released, uint64_t us) {
	sb_log::info("STREAM-BENCH-RELEASE released={released} ms={ms}"_f, released, u32(us / 1000));
}

void noteLoadPart(const char* what, uint64_t us) {
	if (us < 20'000) {
		return;
	}
	sb_log::info("STREAM-BENCH-LOADPART what={what} ms={ms}"_f, capped<48>(what), u32(us / 1000));
}

void noteBind(const char* path, uint64_t acquire_us, uint64_t set_us, int instruction) {
	if (acquire_us + set_us < 20'000) {
		return;
	}
	sb_log::info("STREAM-BENCH-BIND acquire_ms={acquire_ms} set_ms={set_ms} instruction={instruction} path={path}"_f,
	             u32(acquire_us / 1000), u32(set_us / 1000), static_cast<int32_t>(instruction), capped<64>(path));
}

void noteSampleBuild(const char* path, uint64_t begin_us, uint64_t bind_us, uint64_t geometry_us, uint64_t finish_us,
                     uint64_t size_bytes) {
	if (begin_us + bind_us + geometry_us + finish_us < 20'000) {
		return;
	}
	sb_log::info("STREAM-BENCH-BUILD begin_ms={begin_ms} bind_ms={bind_ms} geometry_ms={geometry_ms} "
	             "finish_ms={finish_ms} kib={kib} path={path}"_f,
	             u32(begin_us / 1000), u32(bind_us / 1000), u32(geometry_us / 1000), u32(finish_us / 1000),
	             u32(size_bytes / 1024), capped<64>(path));
}

void registerStreamBench() {
	appLoop.add("stream bench", &step, kTick, 0);
}

} // namespace deluge::bench

#endif // DELUGE_STREAM_BENCH
