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

#pragma once

import std.compat;

/// @file
/// @brief The streaming benchmark: a device image built with DELUGE_STREAM_BENCH plays two songs from the card
/// and reports where each streaming chunk's service time went.
///
/// After boot it loads DELUGE_STREAM_BENCH_SONG_A and measures three phases, each over freshly zeroed counters:
///   - `idle`: 5 s loaded and stopped;
///   - `steady`: 30 s playing;
///   - `load-while-playing`: loading DELUGE_STREAM_BENCH_SONG_B while playing, until 15 s after its load arms its
///     song swap (or completes). A load during playback completes only at the swap, at the end of the current loop.
///
/// Each phase reports, as events on the `stream_bench` log channel (field names in braces; tools/device_events.py lists
/// the ones the tools read), a group at a time:
///   - `STREAM-BENCH-PHASE {phase} {ms} {underrun_wait} {underrun_unassign} {depth_mean_x100} {depth_max}`: how long it
///     ran, the sample data playback needed and did not have, and the loader queue's depth;
///   - `STREAM-BENCH-HIST {phase} {metric} {unit} {n} {mean} {max}`, then a `STREAM-BENCH-BUCKET {phase} {metric} {i}
///     {count}` for each bucket that counted anything: a log2 histogram (bucket 0 holds 0, bucket i holds
///     [2^(i-1), 2^i)) for each of `queue_wait` and `fill` (DelugeResourceStats) and `wake`, `fs_wait`, `read`,
///     `read_meta`, `read_data`, `finish`, `gap`, `pop`, `begin`, `interaction_fs_wait` and `interaction_fs_hold`
///     (DelugeFillTrace), in `us` or `frames`;
///   - `STREAM-BENCH-SCANS {phase}` with `{resident,ptr,free,evict}_{calls,slots}`: the resource manager's chunk-table
///     lookups and the slots they visited;
///   - `STREAM-BENCH-FS {phase}` with `long_waits_<tier>` and `max_us_<tier>`: filesystem waits of 2 ms or more by
///     the tier that held the mutex (interaction, storage, audio);
///   - `STREAM-BENCH-JOB {phase} {name} {max_us} {runs}`: the slowest app-loop jobs;
///   - and `STREAM-BENCH-CARD`, `-LOADER`, `-LOADER-CARD`, `-HOLD`, `-RENDER` and `-VOICEKIND`, each with its phase.
///
/// Along the way: `STREAM-BENCH-BEGIN {first} {second}`, `STREAM-BENCH-LOADED {song} {ok}` for each completed load (a
/// failure unless the song loaded is the one asked for: a browser that cannot find the file loads the nearest one),
/// `STREAM-BENCH-LOADPHASE {phase} {steps} {step_ms} {span_ms}` for each load phase a load stepped through, and
/// `STREAM-BENCH-ARMED {ms}` when the second load arms its swap. Then `STREAM-BENCH-DONE {failures}`. Each failure (a
/// load or stage that cannot finish, the wrong song loaded) is a `STREAM-BENCH-FAIL` event at the error level, before
/// DONE. tools/stream_bench.py boots the image and collects the events.

namespace deluge::bench {

/// Adds the benchmark's job to the app loop.
void registerStreamBench();

/// Notes that one run of the song load's phase @p phase (SongLoader::LoadPhase) took @p us µs, and what its sample
/// walk found, if it walked: holders bound, settled empty, and still in flight. A run of 50 ms or more reports
/// `STREAM-BENCH-LOADSTEP {phase} {ms} {bound} {empty} {in_flight}`.
void noteLoadStep(int phase, uint64_t us, int32_t bound, int32_t empty, int32_t in_flight);

/// The parts of one sample walk the bench accumulates, for noteWalkPart().
enum class WalkPart : uint8_t { InFlightAcquire, CandidatesKey, Collect, Count };

/// Adds @p us µs to part @p part of the sample walk in progress.
void noteWalkPart(WalkPart part, uint64_t us);

/// Ends a sample walk that took @p us µs over @p demands demands: one of 20 ms or more reports
/// `STREAM-BENCH-WALK {ms} {demands} {in_flight_acquire_ms} {candidates_key_ms} {collect_ms}`. Zeroes the parts either
/// way.
void noteWalkEnd(uint64_t us, int32_t demands);

/// Notes that AudioFileManager::releaseUnleasedAudioFiles() freed @p released files in @p us µs; reports
/// `STREAM-BENCH-RELEASE {released} {ms}` every time.
void noteRelease(int32_t released, uint64_t us);

/// Notes that a part of a song load, @p what, took @p us µs. A part of 20 ms or more reports
/// `STREAM-BENCH-LOADPART {what} {ms}`.
void noteLoadPart(const char* what, uint64_t us);

/// Notes the song document's parse at the end of a load's STAGE phase, taking @p parse_us µs. Reports a `LOAD-STAGE
/// {parse_ms}` event.
void noteLoadStage(uint64_t parse_us);

/// Notes the BEGIN phase's parts: taking down the UIs and readying the swap (@p teardown_us), constructing the new
/// Song (@p construct_us), reading it from the parsed document (@p read_us) and claiming the samples already in RAM
/// (@p claim_us), all in µs. Reports a `LOAD-BEGIN` event.
void noteLoadBegin(uint64_t teardown_us, uint64_t construct_us, uint64_t read_us, uint64_t claim_us);

/// Notes that binding the sample at @p path took @p acquire_us µs to collect and @p set_us µs to attach, under cluster
/// load instruction @p instruction. A bind of 20 ms or more reports
/// `STREAM-BENCH-BIND {acquire_ms} {set_ms} {instruction} {path}`.
void noteBind(const char* path, uint64_t acquire_us, uint64_t set_us, int instruction);

/// Notes how long each step of building a Sample from an arrived load took, in µs: AudioFileManager's
/// buildSampleFromLoadResult(). A build of 20 ms or more reports
/// `STREAM-BENCH-BUILD {begin_ms} {bind_ms} {geometry_ms} {finish_ms} {kib} {path}`.
void noteSampleBuild(const char* path, uint64_t begin_us, uint64_t bind_us, uint64_t geometry_us, uint64_t finish_us,
                     uint64_t size_bytes);

} // namespace deluge::bench
