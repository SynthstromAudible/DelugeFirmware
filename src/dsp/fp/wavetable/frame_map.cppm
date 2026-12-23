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
/// @brief The wavetable's frame-axis map: resampling and smoothing a table's frames as one linear map, a mirrored DCT-I
/// over frames at y = j/(F − 1) (both ends included, as the read mirrors them).
export module deluge.dsp.fp.wavetable:frame_map;

import std.compat;
import deluge.dsp.core;

export namespace deluge::dsp::fp::wavetable {

/// @brief The number of DCT-I indices k < @p in_frames whose gain g(k) is not 0: @p in_frames when @p cutoff_cycles ≥
/// (in − 1)/2, otherwise min(in, ⌈2·cutoff⌉) (index k is k/2 cycles, kept below the cutoff). The map's rank.
[[nodiscard]] uint32_t frame_rank(uint32_t in_frames, f32 cutoff_cycles);

/// @brief The map's factors, `W = B · A`: @p analysis `A` (row-major `rank × in`), `A[k][j] = w_j · cos(πkj/(in − 1))`,
/// and @p synthesis `B` (row-major `out × rank`), `B[j′][k] = (2/(in − 1)) · g(k) · c_k · cos(πk·j′/(out − 1))`, rank =
/// frame_rank(). `g(k) = 1` when @p cutoff_cycles ≥ (in − 1)/2 (band-limited interpolation); otherwise a raised cosine:
/// 1 up to 0.75·cutoff, 0 from cutoff, ½(1 + cos(π(f − 0.75c)/(0.25c))) between, f = k/2; `w_0 = w_{in−1} = c_0 =
/// c_{in−1} = ½`, others 1. Built in double off the audio tier, each angle reduced mod 2π first.
/// @pre `in_frames, out_frames ≥ 2`; @p analysis holds `rank × in` floats and @p synthesis `out × rank`.
void frame_factors(uint32_t in_frames, uint32_t out_frames, f32 cutoff_cycles, std::span<f32> analysis,
                   std::span<f32> synthesis);

/// @brief Floats per column block of apply_frame_factors: four q-register accumulators.
inline constexpr std::size_t kFrameBlock = 16;

/// @brief The floats apply_frame_factors' @p block needs: the rank coefficients and a panel of the source's columns,
/// `(rank + in_frames) × kFrameBlock`.
[[nodiscard]] constexpr std::size_t frame_block_floats(uint32_t rank, uint32_t in_frames) {
	return (static_cast<std::size_t>(rank) + in_frames) * kFrameBlock;
}

/// @brief Applies the factors to @p count floats per frame,
/// `out[j′·out_stride + x] = Σ_k B[j′][k] · Σ_j A[k][j] · in[j·in_stride + x]`, one column block at a time: the block's
/// source columns are copied once into a contiguous panel, both products accumulate in registers from L1, and each
/// output is stored once.
/// @pre The factors are frame_factors(@p in_frames, @p out_frames, …) of rank @p rank; `in` holds in_frames frames
/// @p in_stride floats apart and `out` out_frames @p out_stride apart, not overlapping; @p block holds
/// frame_block_floats(rank, in_frames) floats.
void apply_frame_factors(std::span<const f32> analysis, std::span<const f32> synthesis, uint32_t rank,
                         uint32_t in_frames, uint32_t out_frames, std::span<const f32> in, std::span<f32> out,
                         std::size_t in_stride, std::size_t out_stride, std::size_t count, std::span<f32> block);

} // namespace deluge::dsp::fp::wavetable
