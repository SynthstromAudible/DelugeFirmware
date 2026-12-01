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
#include "dsp/float/fft/complex.h"
#include "dsp/float/fft/real_fft.h"
#include "dsp/float/osc/saw_bands.h"
#include "dsp/float/wavetable/table.h"

#include <cstddef>
#include <cstdint>
#include <span>

/// @file
/// @brief The float wavetable build (the wavetable design, §3.2–3.4): each source cycle to a spectrum of harmonics
/// 1…1023, the frame axis resampled or smoothed (frame_map), then each band synthesised by inverse FFT and quantised
/// to int16 with a gain. It allocates nothing: the caller lends every buffer (scratch_sizes) and the transforms.
namespace deluge::dsp::fp::wavetable {

/// @brief The real transform of 2^@p magnitude points, or nullptr when there is none.
using TransformFor = const fft::RealFft* (*)(int32_t magnitude);

/// @brief A source: its cycle length and number of cycles.
struct Source {
	int32_t cycle_size; ///< Samples per cycle, 8…65536.
	uint32_t cycles;    ///< Cycles: 1…kMaxSourceCycles; more than one only for a power-of-two cycle.
};

/// @brief Why a build did not happen.
enum class BuildError : uint8_t {
	NONE,         ///< Built.
	NOT_LOADABLE, ///< The source is not one the loader takes (check()).
	NO_TRANSFORM, ///< A transform the build needs is missing.
};

/// @brief The most cycles a source may have: 1024 (8 MiB of source spectra; the build resamples them to 256 frames).
inline constexpr uint32_t kMaxSourceCycles = 1024;

/// @brief The builder's output revision: bump it whenever a build of the same source writes other samples or gains, so
/// a table cached by an older build is not adopted.
inline constexpr uint16_t kBuildRevision = 1;

/// @brief Whether @p source can be built: a cycle of 8…65536 samples, 1…kMaxSourceCycles cycles, and a cycle that is
/// not a power of two only as the source's one cycle.
[[nodiscard]] BuildError check(Source source);

/// @brief Floats in one frame's spectrum: 1024 complex bins (bin 0, DC, unused; 1…1023 the harmonics).
inline constexpr std::size_t kSpectrumFloats = 2048;

/// @brief The buffers a build of @p source as @p kind needs, in elements.
struct ScratchSizes {
	std::size_t spectra_in;  ///< f32: the source's spectra, kSpectrumFloats per cycle.
	std::size_t spectra_out; ///< f32: the mapped spectra, kSpectrumFloats per table frame (0 when no map runs).
	std::size_t weights;     ///< f32: a frame map's factors, analysis then synthesis (0 when no map runs).
	std::size_t block;       ///< f32: a frame map's column block and panel (frame_block_floats; 0 when no map runs).
	std::size_t cycle;       ///< f32: one source cycle in, one band's frame out.
	std::size_t bins;        ///< fft::Complex: one transform's bins.
};

/// @brief The buffers a build of @p source as @p kind needs.
[[nodiscard]] ScratchSizes scratch_sizes(Source source, Kind kind);

/// @brief The buffers a build works in (at least scratch_sizes()).
struct Scratch {
	std::span<f32> spectra_in;    ///< See ScratchSizes.
	std::span<f32> spectra_out;   ///< See ScratchSizes.
	std::span<f32> weights;       ///< See ScratchSizes.
	std::span<f32> block;         ///< See ScratchSizes.
	std::span<f32> cycle;         ///< See ScratchSizes.
	std::span<fft::Complex> bins; ///< See ScratchSizes.
};

/// @brief Builds one table: fill cycle_input() and add_cycle() once per source cycle, then finish().
class TableBuilder {
public:
	/// @pre check(@p source) is NONE; @p scratch holds scratch_sizes(@p source, @p kind).
	TableBuilder(Source source, Kind kind, Scratch scratch, TransformFor transforms);

	/// @brief Where the next source cycle goes: cycle_size samples, about ±1.
	[[nodiscard]] std::span<f32> cycle_input() const;

	/// @brief Analyses cycle_input() into the next frame's spectrum: harmonics 1…min(1023, N/2), each as its complex
	/// amplitude (DC dropped). A power-of-two cycle takes the FFT (an 8-sample cycle repeated to 16), any other the
	/// DFT.
	[[nodiscard]] BuildError add_cycle();

	/// @brief Writes the table (table_samples(frames_for(kind, cycles)) samples) and its 11 gains.
	/// @details Per band, pass 1 synthesises every frame from the harmonics up to top_harmonic(band) and finds the
	/// band's peak; pass 2 synthesises again and writes round(x · 32767 / peak) (to nearest) and the guard. gain[b] =
	/// peak_b / max_peak · 32768/32767, so the loudest band reads 1.0 at its peak (all 0 when silent). A single cycle
	/// is written twice.
	/// @pre every cycle was added.
	[[nodiscard]] BuildError finish(std::span<int16_t> table, std::span<f32, kSawBands> gains);

private:
	/// @brief Frame @p frame's spectrum among @p spectra.
	[[nodiscard]] static f32* spectrum(std::span<f32> spectra, uint32_t frame) {
		return spectra.data() + (static_cast<std::size_t>(frame) * kSpectrumFloats);
	}

	Source source_;
	Kind kind_;
	Scratch scratch_;
	TransformFor transforms_;
	uint32_t added_ = 0;
};

} // namespace deluge::dsp::fp::wavetable
