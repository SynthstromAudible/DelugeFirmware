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
/// @brief The float_wavetable list's storage: the shared table in SDRAM and the output blocks in on-chip SRAM.

#include "bench/cases.h"

#include "board_config.h" // PLACE_SDRAM_BSS

#include <algorithm>
#include <array>
#include <cstddef>

namespace deluge::bench {

namespace {

using dsp::fp::wt_probe::Layout;
using dsp::fp::wt_probe::layout_bytes;

/// The largest table the list writes: a 1× layout at 256 frames, or a 2× or 4× layout at 64.
constexpr std::size_t kTableBytes = std::max({layout_bytes(Layout::FRAME_MAJOR, 256), layout_bytes(Layout::TILES, 256),
                                              layout_bytes(Layout::PHASE_PAIRS, 64),
                                              layout_bytes(Layout::FRAME_PAIRS, 64), layout_bytes(Layout::QUADS, 64)});

/// The table, in SDRAM as a loaded wavetable's bands would be (about 4.8 MiB).
alignas(16) PLACE_SDRAM_BSS std::array<std::byte, kTableBytes> wavetable_table;

alignas(16) std::array<dsp::f32, kMaxBlock> wavetable_out_mono{};
alignas(16) std::array<dsp::Pack<dsp::f32, 4>, kMaxBlock> wavetable_out_poly4{};

} // namespace

std::span<std::byte> float_wavetable_table() {
	return wavetable_table;
}

dsp::f32 float_wavetable_lane_frequency(std::size_t lane) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	dsp::f32 f = 110.f / 44100.f;
	for (std::size_t i = 0; i < lane; ++i) {
		f = f * 1.5f;
	}
	return f;
}

template <>
std::span<dsp::f32> float_wavetable_out<dsp::f32>() {
	return wavetable_out_mono;
}

template <>
std::span<dsp::Pack<dsp::f32, 4>> float_wavetable_out<dsp::Pack<dsp::f32, 4>>() {
	return wavetable_out_poly4;
}

} // namespace deluge::bench
