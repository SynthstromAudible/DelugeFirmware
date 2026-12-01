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

/// @file
/// @brief The float wavetable load check: a device image built with DELUGE_WAVETABLE_LOAD_BENCH writes a 256-cycle,
/// 2048-sample, 16-bit wavetable WAV (a sine morphing to a naive saw, with a Serum `clm ` chunk and a 40000-byte JUNK
/// chunk that puts the audio past the first cluster) to DELUGE/WTCACHE/BENCH.WAV once the card is ready, then for each
/// float kind deletes its cache record and loads the file through the audio file manager twice: the first load builds
/// and stores the record, the second (after the first is evicted) adopts it. Each load prints, over RTT:
///   `WT-LOAD kind=<plain|rotating> pass=<miss|hit> ok=<0|1> note=<n> frames=<n> total_us=<n> hash_us=<n> read_us=<n>
///   build_us=<n> store_us=<n>`
/// (note: 1 from the cache, 2 built, 3 built with the record not written). Then `WT-LOAD-BOTH distinct=<0|1>` (both
/// kinds resident at once as two objects), and `WT-LOAD-DONE failures=<n>` after the files are deleted; a check that
/// fails prints `WT-LOAD-FAIL <what>` first, including a table whose first frame is not the source's sine.

namespace deluge::bench {

/// Adds the check's job to the app loop.
void registerWavetableLoadBench();

} // namespace deluge::bench
