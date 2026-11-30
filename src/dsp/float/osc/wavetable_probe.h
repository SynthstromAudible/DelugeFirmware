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

#include "dsp/core/sample.h"
#include "dsp/float/osc/saw_bands.h"

#include <algorithm>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>

/// @file
/// @brief The wavetable layout probe (T0 of the float warp wavetable design, §2.3): a synthetic int16 band set in each
/// candidate layout, for the rig to time. The table build (T1) replaces it with the layouts the probe chooses.
namespace deluge::dsp::fp::wt_probe {

/// @brief How a band's int16 samples are arranged. s[j][n] is frame j's sample n; a row is one frame's band.
enum class Layout : uint8_t {
	FRAME_MAJOR, ///< s[j][n], each row followed by its guard (sample 0 again).
	PHASE_PAIRS, ///< (s[j][n], s[j][n + 1]) as one 32-bit entry: a phase-axis pair per load.
	FRAME_PAIRS, ///< (s[j][n], s[j + 1][n]) as one 32-bit entry: a frame-axis pair per load.
	QUADS, ///< (s[j][n], s[j][n + 1], s[j + 1][n], s[j + 1][n + 1]) as one 64-bit entry: a bilinear cell per load.
	TILES, ///< s[j][n] in 4-frame × 4-sample tiles (one 32-byte line), tiles row-major, row-major inside.
};

/// @brief The frames a table of @p frames stores: a single cycle is stored twice, so a frame pair always exists.
[[nodiscard]] constexpr uint32_t stored_frames(uint32_t frames) {
	return std::max(frames, uint32_t{2});
}

/// @brief Bytes in one entry of @p layout.
[[nodiscard]] constexpr std::size_t entry_bytes(Layout layout) {
	switch (layout) {
	case Layout::PHASE_PAIRS:
	case Layout::FRAME_PAIRS:
		return 4;
	case Layout::QUADS:
		return 8;
	case Layout::FRAME_MAJOR:
	case Layout::TILES:
		break;
	}
	return 2;
}

/// @brief Samples in a TILES row of @p band, the guard included, padded to a whole tile.
[[nodiscard]] constexpr std::size_t tile_row_samples(std::size_t band) {
	return 4 * ((band_size(band) + 4) / 4);
}

/// @brief Entries in one row of @p band: a frame's row, or for TILES one tile row's samples (4 frames).
[[nodiscard]] constexpr std::size_t row_entries(Layout layout, std::size_t band) {
	switch (layout) {
	case Layout::PHASE_PAIRS:
	case Layout::QUADS:
		return band_size(band);
	case Layout::TILES:
		return 4 * tile_row_samples(band);
	case Layout::FRAME_MAJOR:
	case Layout::FRAME_PAIRS:
		break;
	}
	return band_size(band) + 1;
}

/// @brief Rows of a band of a table of @p frames: frames, frame pairs, or for TILES tile rows.
[[nodiscard]] constexpr std::size_t rows(Layout layout, uint32_t frames) {
	const std::size_t f = stored_frames(frames);
	switch (layout) {
	case Layout::FRAME_PAIRS:
	case Layout::QUADS:
		return f - 1;
	case Layout::TILES:
		return (f + 3) / 4;
	case Layout::FRAME_MAJOR:
	case Layout::PHASE_PAIRS:
		break;
	}
	return f;
}

/// @brief Band @p band's bytes, rounded up to 16.
[[nodiscard]] constexpr std::size_t band_bytes(Layout layout, uint32_t frames, std::size_t band) {
	const std::size_t raw = rows(layout, frames) * row_entries(layout, band) * entry_bytes(layout);
	return (raw + 15) & ~std::size_t{15};
}

/// @brief Band @p band's first byte in a table of @p frames in @p layout.
[[nodiscard]] constexpr std::size_t band_offset_bytes(Layout layout, uint32_t frames, std::size_t band) {
	std::size_t at = 0;
	for (std::size_t b = 0; b < band; ++b) {
		at += band_bytes(layout, frames, b);
	}
	return at;
}

/// @brief A whole table's bytes.
[[nodiscard]] constexpr std::size_t layout_bytes(Layout layout, uint32_t frames) {
	return band_offset_bytes(layout, frames, kSawBands);
}

/// @brief Frame @p frame's sample @p n of band @p band: a deterministic hash over the whole int16 range.
/// @param n In [0, band_size(band)]; band_size(band) is the guard, sample 0 again.
[[nodiscard]] inline int16_t probe_sample(uint32_t frame, std::size_t band, std::size_t n) {
	if (n == band_size(band)) {
		n = 0;
	}
	uint32_t h =
	    (frame * 0x9E3779B1U) ^ (static_cast<uint32_t>(band) * 0x85EBCA77U) ^ (static_cast<uint32_t>(n) * 0xC2B2AE3DU);
	h ^= h >> 16;
	h *= 0x85EBCA6BU;
	h ^= h >> 13;
	h *= 0xC2B2AE35U;
	h ^= h >> 16;
	return static_cast<int16_t>(h >> 16);
}

/// @brief Writes a table of @p frames in @p layout from probe_sample.
/// @pre `out.size() >= layout_bytes(layout, frames)`.
inline void write_layout(Layout layout, uint32_t frames, std::span<std::byte> out) {
	assert(out.size() >= layout_bytes(layout, frames));
	const uint32_t stored = stored_frames(frames);
	const auto s = [frames, stored](uint32_t j, std::size_t band, std::size_t n) {
		const uint32_t jj = std::min(j, stored - 1);
		return probe_sample(frames == 1 ? 0 : jj, band, n);
	};
	const auto put = [&out](std::size_t at, int16_t v) { std::memcpy(out.data() + at, &v, sizeof v); };
	for (std::size_t band = 0; band < kSawBands; ++band) {
		const std::size_t base = band_offset_bytes(layout, frames, band);
		const std::size_t size = band_size(band);
		std::memset(out.data() + base, 0, band_bytes(layout, frames, band));
		if (layout == Layout::TILES) {
			for (uint32_t j = 0; j < rows(layout, frames) * 4; ++j) {
				for (std::size_t n = 0; n <= size; ++n) {
					put(base + (j >> 2) * row_entries(layout, band) * 2 + (n >> 2) * 32 + (j & 3) * 8 + (n & 3) * 2,
					    s(j, band, n));
				}
			}
			continue;
		}
		const std::size_t entries = row_entries(layout, band);
		const std::size_t bytes = entry_bytes(layout);
		for (uint32_t j = 0; j < rows(layout, frames); ++j) {
			for (std::size_t n = 0; n < entries; ++n) {
				const std::size_t at = base + (j * entries + n) * bytes;
				switch (layout) {
				case Layout::FRAME_MAJOR:
					put(at, s(j, band, n));
					break;
				case Layout::PHASE_PAIRS:
					put(at, s(j, band, n));
					put(at + 2, s(j, band, n + 1));
					break;
				case Layout::FRAME_PAIRS:
					put(at, s(j, band, n));
					put(at + 2, s(j + 1, band, n));
					break;
				case Layout::QUADS:
					put(at, s(j, band, n));
					put(at + 2, s(j, band, n + 1));
					put(at + 4, s(j + 1, band, n));
					put(at + 6, s(j + 1, band, n + 1));
					break;
				case Layout::TILES:
					break;
				}
			}
		}
	}
}

} // namespace deluge::dsp::fp::wt_probe
