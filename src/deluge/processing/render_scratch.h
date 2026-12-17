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

#include "definitions_cxx.hpp" // SSI_TX_BUFFER_NUM_SAMPLES
#include "dsp/core/stereo_sample.h"
#include "dsp/fixed/filter/filter_set.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

/// @file
/// @brief The per-block scratch the render hands its DSP library components.
///
/// A render runs on whichever tier is rendering: the audio tier in real time, or the routine that renders an offline
/// stem export, which the audio tier never renders alongside (it stops rendering while an export runs offline). Each
/// scratch is held only inside one component's render, which calls no other holder of the same scratch, and the
/// renders run one at a time, so one backing per scratch serves every component of its kind.

namespace deluge::render {

/// @brief The voices' working rows, each SSI_TX_BUFFER_NUM_SAMPLES samples, in internal SRAM.
inline constexpr std::size_t kSpareRenderingRows = 4;

/// @brief The voices' four working rows, contiguous and in order. Row 0 is the voice's osc buffer, which runs on into
/// row 1 when the voice renders in stereo (2 × SSI_TX_BUFFER_NUM_SAMPLES samples, its frames interleaved); the FM and
/// ring-mod engines work in rows 2 and 3. A voice holds them only while it renders.
[[nodiscard]] std::array<std::span<dsp::Q<31>>, kSpareRenderingRows> voice_rows();

/// @brief 2 × SSI_TX_BUFFER_NUM_SAMPLES samples of its own, apart from the rows: a time-stretched sample's heads mix
/// into it while it writes its cache, a stereo source's frames interleaved, held inside one voice's sample render. It
/// aliases nothing the render writes, so the sample's output (the osc buffer or the stereo scratch) and a second read
/// of the block (split at a cache cluster) cannot reach it.
[[nodiscard]] std::span<dsp::Q<31>> stretch_temp();

/// @brief Rows 2 and 3 as one span of 2 × SSI_TX_BUFFER_NUM_SAMPLES samples: a voice's stereo source renders mono into
/// it (a stereo-unison sample uses all of it). The FM and ring-mod engines use the same rows; a voice runs one engine.
[[nodiscard]] std::span<dsp::Q<31>> stereo_scratch();

/// @brief A Sound's voice mix: 2 × SSI_TX_BUFFER_NUM_SAMPLES samples (a stereo block) of its own, apart from the rows.
/// One Sound renders at a time, so one backing serves them all.
[[nodiscard]] std::span<dsp::Q<31>> sound_mix();

/// @brief The output stage's capture for the OUTPUT recorders: the whole of the voice rows read as
/// 2 × SSI_TX_BUFFER_NUM_SAMPLES stereo frames. It aliases the rows: the output stage writes it only after every
/// voice of the block has rendered, and no voice renders again until the next block.
[[nodiscard]] std::span<dsp::StereoSample> output_capture();

/// @brief The scratch every filter set shares (the voices' and the host chains'): room for a stereo block of
/// SSI_TX_BUFFER_NUM_SAMPLES frames each for the fades and for the parallel route's copy.
[[nodiscard]] dsp::fixed::FilterScratch filter_scratch();

/// @brief The hard-sync scratch the voice's sources and the ring-mod engine share: one block of samples plus 4.
[[nodiscard]] std::span<dsp::Q<31>> osc_sync_scratch();

} // namespace deluge::render
