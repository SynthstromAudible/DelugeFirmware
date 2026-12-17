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

#include "processing/render_scratch.h"

#include "board_config.h" // PLACE_INTERNAL_FRUNK, CACHE_LINE_SIZE
#include "dsp/core/fixed_point.h"
#include "dsp/core/stereo_sample.h"
#include "dsp/fixed/filter/filter_set.h"

#include <array>
#include <cstddef>
#include <span>

namespace deluge::render {

namespace {

/// Two samples per frame, for a stereo block.
constexpr std::size_t kFilterScratchSamples = SSI_TX_BUFFER_NUM_SAMPLES * 2;

std::array<dsp::Q<31>, kFilterScratchSamples> filter_fade{};
std::array<dsp::Q<31>, kFilterScratchSamples> filter_parallel{};

/// In internal SRAM: the sources read it every sample of a synced block.
PLACE_INTERNAL_FRUNK dsp::Q<31> osc_sync[SSI_TX_BUFFER_NUM_SAMPLES + 4] __attribute__((aligned(CACHE_LINE_SIZE)));

/// The voices' working rows (voice_rows() and the views over them). In internal SRAM: a voice reads and writes them
/// every sample.
PLACE_INTERNAL_FRUNK dsp::Q<31> voice_scratch[kSpareRenderingRows][SSI_TX_BUFFER_NUM_SAMPLES]
    __attribute__((aligned(CACHE_LINE_SIZE)));

/// A Sound's voice mix (sound_mix()).
alignas(CACHE_LINE_SIZE) std::array<dsp::Q<31>, SSI_TX_BUFFER_NUM_SAMPLES * 2> sound_mix_storage{};

/// A time-stretched sample's heads, mixed while it writes its cache (stretch_temp()).
alignas(CACHE_LINE_SIZE) std::array<dsp::Q<31>, SSI_TX_BUFFER_NUM_SAMPLES * 2> stretch_temp_storage{};

} // namespace

dsp::fixed::FilterScratch filter_scratch() {
	return {.fade = filter_fade, .parallel = filter_parallel};
}

std::span<dsp::Q<31>> osc_sync_scratch() {
	return osc_sync;
}

std::array<std::span<dsp::Q<31>>, kSpareRenderingRows> voice_rows() {
	return {voice_scratch[0], voice_scratch[1], voice_scratch[2], voice_scratch[3]};
}

std::span<dsp::Q<31>> stretch_temp() {
	return stretch_temp_storage;
}

std::span<dsp::Q<31>> stereo_scratch() {
	// Rows 2 and 3 are adjacent in the one array, so they read as one span
	return {&voice_scratch[2][0], SSI_TX_BUFFER_NUM_SAMPLES * 2};
}

std::span<dsp::Q<31>> sound_mix() {
	return sound_mix_storage;
}

std::span<dsp::StereoSample> output_capture() {
	// The rows' words as stereo frames: a StereoSample is two Q<31>, standard layout, with no padding
	static_assert(sizeof(dsp::StereoSample) == 2 * sizeof(dsp::Q<31>));
	return {reinterpret_cast<dsp::StereoSample*>(&voice_scratch[0][0]),
	        kSpareRenderingRows * SSI_TX_BUFFER_NUM_SAMPLES / 2};
}

} // namespace deluge::render
