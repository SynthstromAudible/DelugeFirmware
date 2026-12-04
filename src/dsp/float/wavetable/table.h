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
#include <array>
#include <cstddef>
#include <cstdint>

/// @file
/// @brief The float warp wavetable's geometry (T0's frame-major layout, docs/dev/a9_dsp_performance.md, "Float
/// wavetable"), its two kinds' frame counts and frame-axis cutoffs (the wavetable design, §3.2–3.4), and the view a
/// read takes.
namespace deluge::dsp::fp::wavetable {

inline constexpr uint32_t kMaxFrames = 256;        ///< The most frames a table holds; more are resampled.
inline constexpr std::size_t kTopHarmonic = 1023;  ///< The highest harmonic a 2048-sample cycle keeps.
inline constexpr uint32_t kRotatingMinFrames = 64; ///< A rotating table's frame axis is upsampled to at least this.

/// @brief The two shapes' tables: the plain wavetable's (the source frames) and the rotating one's (smoothed).
enum class Kind : uint8_t {
	PLAIN,    ///< WAVETABLE: the source frames, resampled only above kMaxFrames.
	ROTATING, ///< WAVETABLE_2D: upsampled to kRotatingMinFrames, smoothed along the frames.
};

/// @brief Band @p band's highest harmonic: 2^(10 − band), at most kTopHarmonic.
[[nodiscard]] constexpr std::size_t top_harmonic(std::size_t band) {
	return std::min(kTopHarmonic, std::size_t{1024} >> band);
}

/// @brief The frames a table of @p kind holds for a source of @p source_frames cycles.
[[nodiscard]] constexpr uint32_t frames_for(Kind kind, uint32_t source_frames) {
	const uint32_t kept = std::min(source_frames, kMaxFrames);
	if (kind == Kind::PLAIN || source_frames == 1) {
		return kept;
	}
	return std::max(kept, kRotatingMinFrames);
}

/// @brief The frame-axis cutoff, in cycles per unit frame range, of a table of @p kind from @p source_frames cycles; 0
/// when its frames need no map.
[[nodiscard]] constexpr f32 frame_cutoff(Kind kind, uint32_t source_frames) {
	if (kind == Kind::ROTATING && source_frames > 1) {
		const f32 nyquist = static_cast<f32>(std::min(source_frames, kMaxFrames)) / 2.f;
		return std::min(nyquist, static_cast<f32>(frames_for(kind, source_frames)) / 8.f);
	}
	if (source_frames > kMaxFrames) {
		return static_cast<f32>(kMaxFrames) / 2.f;
	}
	return 0.f;
}

/// @brief The frames a table of @p frames stores: a single cycle is stored twice, so a frame pair always exists.
[[nodiscard]] constexpr uint32_t stored_frames(uint32_t frames) {
	return std::max(frames, uint32_t{2});
}

/// @brief Samples in one frame's row of @p band: the band's samples and its guard (sample 0 again).
[[nodiscard]] constexpr std::size_t row_samples(std::size_t band) {
	return band_size(band) + 1;
}

/// @brief Band @p band's samples in a table of @p frames, rounded up to 8 (16 bytes).
[[nodiscard]] constexpr std::size_t band_samples(uint32_t frames, std::size_t band) {
	return ((stored_frames(frames) * row_samples(band)) + 7) & ~std::size_t{7};
}

/// @brief Band @p band's first sample in a table of @p frames.
[[nodiscard]] constexpr std::size_t band_offset(uint32_t frames, std::size_t band) {
	std::size_t at = 0;
	for (std::size_t b = 0; b < band; ++b) {
		at += band_samples(frames, b);
	}
	return at;
}

/// @brief A whole table's samples.
[[nodiscard]] constexpr std::size_t table_samples(uint32_t frames) {
	return band_offset(frames, kSawBands);
}

/// @brief A built table, as a read takes it: its int16 samples (table_samples(frames)), its frames, and each band's
/// gain (a sample s reads as s · 2^−15 · gain).
struct View {
	const int16_t* samples;          ///< The table's first sample.
	uint32_t frames;                 ///< Its frames (a single cycle is stored twice).
	std::array<f32, kSawBands> gain; ///< Each band's gain.
};

} // namespace deluge::dsp::fp::wavetable
