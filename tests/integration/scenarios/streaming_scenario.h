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

/// @brief Host-only C-ABI bridge for the streaming-underrun harness (the Rust/Embassy
///        `host_app` BSP, `src/platform/device/src/runtime/host/scenario.rs`).
///
/// Lets the harness drive a REAL song load, REAL playback, and a REAL concurrent output
/// recording headlessly — the exact application entry points a user's LOAD/PLAY/RECORD
/// button presses reach (SongLoader, PlaybackHandler, AudioRecorder), minus the button/HID
/// layer. None of it changes their behaviour; every function is a thin, direct call into
/// existing production code.
///
/// @note `DELUGE_HOST`-only (see src/platform/host/CMakeLists.txt's `add_compile_definitions(DELUGE_HOST)`):
///       compiled into every x86 host build (the Rust Embassy `host_app` and its
///       harnesses), never into the ARM device firmware. Called by the Rust host runtime's streaming scenario
///       (`scenario.rs`) and by the `stem_export` scenario (`stem_export_scenario.cpp`).
///
/// ## Song load
/// The loader takes a path, so the load needs no browser listing: `deluge_scenario_song_listing_in_progress` always
/// reports false, and is kept so its callers' listing stage passes straight through.

#include <cstdint>

extern "C" {

/// @brief Point `currentSong` at @p full_path, ahead of deluge_scenario_commit_song_load() (the headless
///        load sequence an offline render uses).
/// @param full_path Song path (e.g. `"SONGS/Cordae.json"` — same shape
///                   `Song::setSongFullPath` expects).
/// @return False only if `currentSong` isn't set yet (boot hasn't reached
///         `deluge_boot()`'s `setupBlankSong()`).
bool deluge_scenario_begin_song_load(const char* full_path);

/// @brief Whether a song listing is in flight: never, since the loader takes a path.
/// @return False.
bool deluge_scenario_song_listing_in_progress();

/// @brief Run deluge_scenario_begin_song_load() and latch its result.
///
/// Calls it directly; the start/done/ok shape is kept for its callers. Poll
/// deluge_scenario_song_load_begin_done() for
/// completion, then deluge_scenario_song_load_begin_ok() for the result (the same
/// value deluge_scenario_begin_song_load() itself would have returned).
/// @param full_path Song path (e.g. `"SONGS/Cordae.json"`).
void deluge_scenario_start_song_load(const char* full_path);

/// @brief Whether the dispatch started by deluge_scenario_start_song_load() has run.
/// @return True once the dispatched call has run.
bool deluge_scenario_song_load_begin_done();

/// @brief Once deluge_scenario_song_load_begin_done() is true, the result
///        deluge_scenario_begin_song_load() itself returned.
/// @return The result deluge_scenario_begin_song_load() would have returned.
bool deluge_scenario_song_load_begin_ok();

/// @brief Commit the load: start `SongLoader::beginLoad()`, which returns straight away.
///
/// The song browser's load, minus its `LASTOPENED` settings-file write (irrelevant to the harness). Poll
/// deluge_scenario_song_load_in_progress() for completion.
/// @return False, with nothing started, when the song deluge_scenario_begin_song_load() named is not on the
///         card.
bool deluge_scenario_commit_song_load();

/// @brief Whether a load committed by deluge_scenario_commit_song_load() is still running.
/// @return `SongLoader::isLoadingSong()`.
bool deluge_scenario_song_load_in_progress();

/// @brief Switch to the arrangement view and press PLAY (`PlaybackHandler::playButtonPressed`,
///        internal-clock branch).
///
/// Starts real-time arrangement playback of the current song, which is what drives the
/// real sample-streaming loader.
void deluge_scenario_start_playback();

/// @brief Whether playback (either clock) is active.
/// @return `PlaybackHandler::isEitherClockActive()`.
bool deluge_scenario_playback_active();

/// @brief Start a real-time recording of the master output to a WAV file on the card
///        (`deluge::recording::beginOutputRecording` — the same mechanism a RECORD button
///        press with nothing armed starts).
///
/// Runs concurrently with playback/streaming.
/// @return Whether the recording was started successfully.
bool deluge_scenario_start_recording();

/// @brief Debug-only: the raw `currentUIMode` bitmask (`origin/main:src/deluge/gui/ui/ui.h`'s
///        `currentUIMode` (`origin/main:src/deluge/gui/ui/ui.h`) global).
///
/// Lets a harness stuck waiting on deluge_scenario_song_load_in_progress() distinguish
/// which phase of the song load it's parked in (e.g.
/// the essential-samples gate vs. the song load's armed swap) without a
/// debugger attach. Not part of the scenario's normal control flow.
/// @return What the UI holds (`deluge::ports::view::gestures`), as its word.
uint32_t deluge_scenario_debug_ui_mode();

/// @brief Debug-only: finer-grained load-state bits than deluge_scenario_debug_ui_mode().
///
/// Distinguishes "still reading the song in" from "past BEGIN" while a harness is stuck waiting for load
/// completion.
/// @return Bit 0 = `SongLoader::isLoadingSong()` itself; bit 1 = the loader is still staging the song, before
///         any UI is torn down.
uint32_t deluge_scenario_debug_load_state();

/// @brief Start a full offline `StemExport` run (sets
///        `renderOffline`/`exportToSilence`, then calls `StemExport::startStemExportProcess`, as an offline render
///        does).
///
/// Returns immediately — the export's own pump task advances it a step at a time.
/// Poll deluge_scenario_stem_export_done() for completion.
/// @param mode `StemExportType` (CLIP=0, TRACK=1, DRUM=2, MIXDOWN=3 — see
///             `definitions_cxx.hpp`), carried as `int32_t` per the FFI fixed-width
///             convention rather than the C++ enum type directly.
void deluge_scenario_start_stem_export(int32_t mode);

/// @brief Whether the export started by deluge_scenario_start_stem_export() has
///        finished.
///
/// Reads `StemExport::isExportInFlight()`, not `!stemExport.processStarted`: that flag
/// reads false both before an export has started and after it has finished.
/// @return True once the export has fully completed (or aborted).
bool deluge_scenario_stem_export_done();

/// @brief Copy every `.WAV` the just-finished export wrote (`StemExport::lastExportFolderPath`) out of the
///        mounted card image to a real host directory, then remove them and that folder from the image.
///
/// The removal keeps the cached, shared card image from filling up across runs, and keeps every render of a
/// song landing in the same unnumbered folder.
///
/// Reads each stem via the C
/// FatFS API (the same one `StemExport`/`AudioRecorder` wrote through) and writes
/// it out with the host libc file API. Call only after
/// deluge_scenario_stem_export_done() reports true.
/// @param out_dir Host directory to copy the stems into (created if missing).
void deluge_scenario_copy_stems_out(const char* out_dir);

} // extern "C"
