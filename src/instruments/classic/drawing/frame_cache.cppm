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

/// @file
/// @brief A wavetable's drawing frames: six frames evenly spaced through the table, each resampled to 128 points,
/// made where the table is built (the interaction tier) and read by the UI. The UI never reads a table itself.
export module deluge.instruments.classic.drawing:frame_cache;

import std.compat;

export namespace deluge::instruments::classic::drawing {

/// @brief A table's six drawing frames and how many times they have been filled.
struct FrameCache {
	std::array<std::array<float, 128>, 6> frames{}; ///< Frame `round(k · (frame_count − 1) / 5)` at k.
	uint32_t version = 0;                           ///< Moves on each fill.
};

/// @brief Fills @p out from @p table, @p frame_count frames of @p frame_len in order: frame k is the table's frame
/// `round(k · (frame_count − 1) / 5)` (a one-frame table's six frames are its one), resampled to 128 points around
/// the cycle by linear interpolation; @p out's version moves on.
void cache_frames(std::span<const float> table, uint32_t frame_count, uint32_t frame_len, FrameCache& out);
/// @brief cache_frames() over a table's int16 samples, as the loaders store them: frame f's @p frame_len samples at
/// `f · frame_stride` (a stride past the frame holds the loaders' guard samples), each read as `sample · scale`.
void cache_frames(std::span<const int16_t> table, uint32_t frame_count, uint32_t frame_len, uint32_t frame_stride,
                  float scale, FrameCache& out);

/// @brief [interaction] The cache beside @p table, made empty if it has none.
[[nodiscard]] FrameCache& frames_for(const void* table);
/// @brief [interaction] The cache beside @p table; null when none.
[[nodiscard]] const FrameCache* frame_cache_for(const void* table);
/// @brief [interaction] Forgets @p table's cache: a table calls it as it goes, so a later table at its address does
/// not find its frames.
void drop_frames(const void* table);

} // namespace deluge::instruments::classic::drawing
