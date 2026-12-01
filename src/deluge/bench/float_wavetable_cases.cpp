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
#include "dsp/float/fft/real_fft.h"
#include "dsp/float/fft/twiddles.h"
#include "dsp/float/math/sine.h"
#include "dsp/float/wavetable/frame_map.h"
#include "dsp/float/wavetable/table_builder.h"

#include <array>
#include <cstddef>
#include <optional>

namespace deluge::bench {

namespace {

/// The largest table the list writes: 256 frames.
constexpr std::size_t kTableBytes = dsp::fp::wt_probe::table_bytes(256);

/// The table, in SDRAM as a loaded wavetable's bands would be (about 4.8 MiB).
alignas(16) PLACE_SDRAM_BSS std::array<std::byte, kTableBytes> wavetable_table;

alignas(16) std::array<dsp::f32, kMaxBlock> wavetable_out_mono{};
alignas(16) std::array<dsp::Pack<dsp::f32, 4>, kMaxBlock> wavetable_out_poly4{};

namespace fft = dsp::fp::fft;
namespace wt = dsp::fp::wavetable;

/// The largest source the bench builds: 300 cycles of 2048 (resampled to 256 frames); each spectra set holds it.
constexpr wt::Source kLargestSource{.cycle_size = 2048, .cycles = 300};
constexpr std::size_t kSpectraFloats = std::size_t{kLargestSource.cycles} * wt::kSpectrumFloats;
constexpr std::size_t kWeightsFloats = std::size_t{256} * (kLargestSource.cycles + 256); // the factors at rank 256
constexpr std::size_t kBlockFloats = wt::frame_block_floats(256, kLargestSource.cycles);
constexpr std::size_t kCycleFloats = 2048;
constexpr std::size_t kBins = 1025;
constexpr int32_t kFirstMagnitude = 9;
constexpr int32_t kLastMagnitude = 11;

/// The build's scratch: two spectra sets, the factors, a column block, a cycle, the bins, then each transform's
/// block.
constexpr std::size_t transform_bytes() {
	std::size_t bytes = 0;
	for (int32_t m = kFirstMagnitude; m <= kLastMagnitude; ++m) {
		bytes += fft::storage_bytes(m);
	}
	return bytes;
}
constexpr std::size_t kScratchBytes =
    (sizeof(dsp::f32) * ((2 * kSpectraFloats) + kWeightsFloats + kBlockFloats + kCycleFloats))
    + (sizeof(fft::Complex) * kBins) + transform_bytes();
alignas(16) PLACE_SDRAM_BSS std::array<std::byte, kScratchBytes> wavetable_scratch;

std::array<std::optional<fft::RealFft>, kLastMagnitude + 1> wavetable_transforms{};

/// The last build's table: its view over wavetable_table (frames 0 when none).
dsp::fp::wavetable::View built_view{.samples = nullptr, .frames = 0, .gain = {}};

/// The source's two ends, one 2048-sample cycle each: a sine and a naive saw, mixed per frame.
alignas(16) std::array<dsp::f32, 2048> source_sine{};
alignas(16) std::array<dsp::f32, 2048> source_saw{};

const fft::RealFft* bench_transform(int32_t magnitude) {
	if (magnitude < kFirstMagnitude || magnitude > kLastMagnitude || !wavetable_transforms[magnitude]) {
		return nullptr;
	}
	return &*wavetable_transforms[magnitude];
}

} // namespace

void prepare_float_wavetable_build() {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	for (std::size_t n = 0; n < 2048; ++n) {
		const dsp::f32 phase = static_cast<dsp::f32>(n) / 2048.f;
		source_sine[n] = dsp::fp::sine_unit(phase);
		source_saw[n] = (2.f * phase) - 1.f;
	}
	std::byte* at = wavetable_scratch.data() + (kScratchBytes - transform_bytes());
	for (int32_t m = kFirstMagnitude; m <= kLastMagnitude; ++m) {
		fft::Layout layout = fft::lay_out({at, fft::storage_bytes(m)}, m);
		fft::factor(layout.twiddles);
		fft::generate_stage_twiddles(layout.twiddles);
		fft::generate_super_twiddles(layout.twiddles);
		wavetable_transforms[m].emplace(layout.twiddles, layout.scratch);
		at += fft::storage_bytes(m);
	}
}

bool build_float_wavetable(wt::Kind kind, uint32_t frames) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	const wt::Source source{.cycle_size = 2048, .cycles = frames};
	auto* floats = reinterpret_cast<dsp::f32*>(wavetable_scratch.data());
	const std::span<dsp::f32> spectra_in{floats, kSpectraFloats};
	const std::span<dsp::f32> spectra_out{floats + kSpectraFloats, kSpectraFloats};
	const std::span<dsp::f32> weights{floats + (2 * kSpectraFloats), kWeightsFloats};
	const std::span<dsp::f32> block{floats + (2 * kSpectraFloats) + kWeightsFloats, kBlockFloats};
	const std::span<dsp::f32> cycle{block.data() + kBlockFloats, kCycleFloats};
	const std::span<fft::Complex> bins{reinterpret_cast<fft::Complex*>(cycle.data() + kCycleFloats), kBins};
	static_assert(kLargestSource.cycles * wt::kSpectrumFloats <= kSpectraFloats);
	const wt::ScratchSizes sizes = wt::scratch_sizes(source, kind);
	if (sizes.weights > kWeightsFloats || sizes.block > kBlockFloats) {
		return false;
	}
	wt::TableBuilder builder{source,
	                         kind,
	                         {.spectra_in = spectra_in,
	                          .spectra_out = spectra_out,
	                          .weights = weights,
	                          .block = block,
	                          .cycle = cycle,
	                          .bins = bins},
	                         bench_transform};
	for (uint32_t j = 0; j < frames; ++j) {
		const dsp::f32 t = frames > 1 ? static_cast<dsp::f32>(j) / static_cast<dsp::f32>(frames - 1) : 0.f;
		const std::span<dsp::f32> in = builder.cycle_input();
		for (std::size_t n = 0; n < in.size(); ++n) {
			in[n] = ((1.f - t) * source_sine[n]) + (t * source_saw[n]);
		}
		if (builder.add_cycle() != wt::BuildError::NONE) {
			return false;
		}
	}
	const std::span<int16_t> table{reinterpret_cast<int16_t*>(wavetable_table.data()), wt::table_samples(256)};
	built_view.frames = 0;
	if (builder.finish(table, built_view.gain) != wt::BuildError::NONE) {
		return false;
	}
	built_view.samples = table.data();
	built_view.frames = wt::frames_for(kind, frames);
	return true;
}

const dsp::fp::wavetable::View* float_wavetable_built(uint32_t frames) {
	static bool prepared = false;
	if (!prepared) {
		prepare_float_wavetable_build();
		prepared = true;
	}
	if (built_view.frames != frames && !build_float_wavetable(wt::Kind::PLAIN, frames)) {
		return nullptr;
	}
	return &built_view;
}

void float_wavetable_map_256() {
	auto* floats = reinterpret_cast<dsp::f32*>(wavetable_scratch.data());
	const std::span<dsp::f32> spectra_in{floats, kSpectraFloats};
	const std::span<dsp::f32> spectra_out{floats + kSpectraFloats, kSpectraFloats};
	const std::span<dsp::f32> weights{floats + (2 * kSpectraFloats), kWeightsFloats};
	const std::span<dsp::f32> block{weights.data() + kWeightsFloats, kBlockFloats};
	const uint32_t rank = wt::frame_rank(256, 32.f);
	const std::span<dsp::f32> analysis = weights.first(std::size_t{rank} * 256);
	const std::span<dsp::f32> synthesis = weights.subspan(analysis.size(), std::size_t{256} * rank);
	wt::frame_factors(256, 256, 32.f, analysis, synthesis);
	wt::apply_frame_factors(analysis, synthesis, rank, 256, 256, spectra_in, spectra_out, wt::kSpectrumFloats,
	                        wt::kSpectrumFloats, wt::kSpectrumFloats, block);
}

void float_wavetable_transforms(bool inverse, uint32_t count) {
	auto* floats = reinterpret_cast<dsp::f32*>(wavetable_scratch.data());
	const std::span<dsp::f32> samples{floats + (2 * kSpectraFloats) + kWeightsFloats + kBlockFloats, kCycleFloats};
	const std::span<fft::Complex> bins{reinterpret_cast<fft::Complex*>(samples.data() + kCycleFloats), kBins};
	const fft::RealFft& transform = *bench_transform(11);
	for (uint32_t i = 0; i < count; ++i) {
		if (inverse) {
			transform.inverse(bins, samples);
		}
		else {
			transform.forward(samples, bins);
		}
	}
}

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
