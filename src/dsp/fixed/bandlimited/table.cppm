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

export module deluge.dsp.fixed.bandlimited:table;

import std.compat;

export namespace deluge::dsp::fixed {

/// @brief A band-limited wave lookup table: the int16 samples plus the magnitude that
/// says how the phase indexes them.
///
/// `magnitude` is the table's resolution exponent: an oscillator picks the entry with
/// `index = phase >> (32 - magnitude)` (so the table holds 2^magnitude entries, plus a
/// trailing neighbour for interpolation). It is held explicitly rather than derived
/// from the span, so it matches the legacy `tableSizeMagnitude` exactly.
///
/// Every table definition carries `alignas(16)`. The oscillators read the samples through NEON
/// lane loads, and a `const int16_t[]` is only 2-byte-aligned by default: the tables are an odd
/// number of samples long, so consecutive tables alternate 4-byte alignment. On the device an
/// unaligned one produced an alignment data abort inside the wave render; aligned loads are also
/// faster on the Cortex-A9.
struct Table {
	std::span<const int16_t> samples;
	int32_t magnitude;
};

} // namespace deluge::dsp::fixed
