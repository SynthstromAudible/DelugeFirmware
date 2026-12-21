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

#include "dsp/float/wavetable/table_builder.h"

#include "dsp/core/sample.h"
#include "dsp/float/fft/complex.h"
#include "dsp/float/fft/real_dft.h"
#include "dsp/float/fft/real_fft.h"
#include "dsp/float/osc/saw_bands.h"
#include "dsp/float/wavetable/frame_map.h"
#include "dsp/float/wavetable/quantise.h"
#include "dsp/float/wavetable/table.h"

import std.compat;
import deluge.base.contract;

namespace deluge::dsp::fp::wavetable {

namespace {

constexpr int32_t kMinCycle = 8;
constexpr int32_t kMaxCycle = 65536;

/// @brief A band whose peak is at or below this is silent: −120 dB against the ±1 input, above any transform's
/// rounding residue (a constant's non-power-of-two DFT leaves ~1e-13 in every bin).
constexpr f32 kSilentPeak = 1e-6f;

/// @brief Whether a build of @p source as @p kind maps its frames.
[[nodiscard]] bool maps_frames(Source source, Kind kind) {
	return source.cycles > 1
	       && (frame_cutoff(kind, source.cycles) > 0.f || frames_for(kind, source.cycles) != source.cycles);
}

} // namespace

BuildError check(Source source) {
	if (source.cycle_size < kMinCycle || source.cycle_size > kMaxCycle || source.cycles == 0
	    || source.cycles > kMaxSourceCycles) {
		return BuildError::NOT_LOADABLE;
	}
	if (!std::has_single_bit(static_cast<uint32_t>(source.cycle_size)) && source.cycles > 1) {
		return BuildError::NOT_LOADABLE;
	}
	return BuildError::NONE;
}

ScratchSizes scratch_sizes(Source source, Kind kind) {
	const uint32_t frames = frames_for(kind, source.cycles);
	const bool maps = maps_frames(source, kind);
	const auto size = static_cast<std::size_t>(source.cycle_size);
	std::size_t weights = 0;
	std::size_t block = 0;
	if (maps) {
		const f32 cutoff = frame_cutoff(kind, source.cycles);
		const std::size_t rank = frame_rank(source.cycles, cutoff);
		weights = rank * (source.cycles + frames);
		block = frame_block_floats(static_cast<uint32_t>(rank), source.cycles);
		// A rotating band whose harmonics stop below the cutoff maps its frames again, frames to frames.
#pragma clang loop vectorize(disable) interleave(disable) // sizes once a table: nothing to gain
		for (std::size_t b = 0; kind == Kind::ROTATING && b < kSawBands; ++b) {
			const std::size_t top = top_harmonic(b);
			if (static_cast<f32>(top) < cutoff) {
				const std::size_t band_rank = frame_rank(frames, static_cast<f32>(top));
				weights = std::max(weights, band_rank * 2 * frames);
				block = std::max(block, frame_block_floats(static_cast<uint32_t>(band_rank), frames));
			}
		}
	}
	return {.spectra_in = source.cycles * kSpectrumFloats,
	        .spectra_out = maps ? frames * kSpectrumFloats : 0,
	        .weights = weights,
	        .block = block,
	        .cycle = std::max(size, std::size_t{2048}),
	        .bins = std::max((size / 2) + 1, std::size_t{1025})};
}

namespace {

/// @brief Maps @p count floats of @p in_frames frames to @p out_frames under @p cutoff through the factors, built in
/// @p scratch's weights.
void map_frames(const Scratch& scratch, uint32_t in_frames, uint32_t out_frames, f32 cutoff, std::span<const f32> in,
                std::span<f32> out, std::size_t in_stride, std::size_t out_stride, std::size_t count) {
	const uint32_t rank = frame_rank(in_frames, cutoff);
	const std::span<f32> analysis = scratch.weights.first(static_cast<std::size_t>(rank) * in_frames);
	const std::span<f32> synthesis =
	    scratch.weights.subspan(analysis.size(), static_cast<std::size_t>(out_frames) * rank);
	frame_factors(in_frames, out_frames, cutoff, analysis, synthesis);
	apply_frame_factors(analysis, synthesis, rank, in_frames, out_frames, in, out, in_stride, out_stride, count,
	                    scratch.block);
}

} // namespace

TableBuilder::TableBuilder(Source source, Kind kind, Scratch scratch, TransformFor transforms)
    : source_{source}, kind_{kind}, scratch_{scratch}, transforms_{transforms} {
	deluge::contract::audit(check(source) == BuildError::NONE);
	[[maybe_unused]] const ScratchSizes sizes = scratch_sizes(source, kind);
	deluge::contract::audit(scratch.spectra_in.size() >= sizes.spectra_in
	                        && scratch.spectra_out.size() >= sizes.spectra_out
	                        && scratch.weights.size() >= sizes.weights && scratch.block.size() >= sizes.block
	                        && scratch.cycle.size() >= sizes.cycle && scratch.bins.size() >= sizes.bins);
}

std::span<f32> TableBuilder::cycle_input() const {
	return scratch_.cycle.first(static_cast<std::size_t>(source_.cycle_size));
}

BuildError TableBuilder::add_cycle() {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	deluge::contract::audit(added_ < source_.cycles);
	auto n = static_cast<std::size_t>(source_.cycle_size);
	std::size_t bin_step = 1; // bins per harmonic
	if (std::has_single_bit(n)) {
		if (n == kMinCycle) {
			// Below the smallest transform: two periods, whose harmonic h is bin 2h.
			std::copy_n(scratch_.cycle.data(), n, scratch_.cycle.data() + n);
			n *= 2;
			bin_step = 2;
		}
		const fft::RealFft* transform = transforms_(std::countr_zero(n));
		if (transform == nullptr) {
			return BuildError::NO_TRANSFORM;
		}
		transform->forward(scratch_.cycle.first(n), scratch_.bins.first((n / 2) + 1));
	}
	else {
		fft::real_dft(scratch_.cycle.first(n), scratch_.bins.first(std::min(n / 2, kTopHarmonic) + 1));
	}
	// Harmonic h's complex amplitude: 2X/N, but X/N for a Nyquist bin (the real DFT weights it once).
	f32* out = spectrum(scratch_.spectra_in, added_);
	std::fill_n(out, kSpectrumFloats, 0.f);
	const std::size_t harmonics = std::min((n / bin_step) / 2, kTopHarmonic);
	const f32 scale = 2.f / static_cast<f32>(n);
#pragma clang loop vectorize(disable) interleave(disable) // strided bins, once a table: nothing to gain
	for (std::size_t h = 1; h <= harmonics; ++h) {
		const fft::Complex x = scratch_.bins[h * bin_step];
		const bool nyquist = (h * bin_step * 2 == n);
		const f32 s = nyquist ? scale * 0.5f : scale;
		out[2 * h] = x.r * s;
		out[(2 * h) + 1] = x.i * s;
	}
	added_++;
	return BuildError::NONE;
}

BuildError TableBuilder::finish(std::span<int16_t> table, std::span<f32, kSawBands> gains) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	const uint32_t frames = frames_for(kind_, source_.cycles);
	// Under the switch, not only inside audit: evaluated early, the reads move the code around them.
	if constexpr (deluge::contract::kAudit) {
		deluge::contract::audit(added_ == source_.cycles);
		deluge::contract::audit(table.size() >= table_samples(frames));
	}
	std::fill(table.begin(), table.begin() + static_cast<std::ptrdiff_t>(table_samples(frames)), int16_t{0});
	// The frame axis: resampled above kMaxFrames, upsampled and smoothed for a rotating table.
	std::span<f32> spectra = scratch_.spectra_in;
	const f32 cutoff = frame_cutoff(kind_, source_.cycles);
	if (maps_frames(source_, kind_)) {
		map_frames(scratch_, source_.cycles, frames, cutoff, scratch_.spectra_in, scratch_.spectra_out, kSpectrumFloats,
		           kSpectrumFloats, kSpectrumFloats);
		spectra = scratch_.spectra_out;
	}

	std::array<f32, kSawBands> peaks{};
	for (std::size_t b = 0; b < kSawBands; ++b) {
		const std::size_t size = band_size(b);
		const std::size_t top = top_harmonic(b);
		const fft::RealFft* transform = transforms_(static_cast<int32_t>(band_bits(b)));
		if (transform == nullptr) {
			return BuildError::NO_TRANSFORM;
		}
		// A rotating band whose harmonics stop below the frame cutoff smooths its frame axis to them too, into a
		// compact copy of its harmonics in spectra_in (free once the frames are mapped).
		const f32* band_spectra = spectra.data();
		std::size_t band_stride = kSpectrumFloats;
		if (kind_ == Kind::ROTATING && frames > 1 && static_cast<f32>(top) < cutoff) {
			band_stride = 2 * (top + 1);
			deluge::contract::audit(scratch_.spectra_in.size() >= frames * band_stride);
			const std::size_t in_stride = kSpectrumFloats; // the mapped spectra, read
			const std::size_t out_stride = band_stride;    // the compact copy, written
			const std::size_t count = band_stride;         // the band's harmonics 0…top, as floats
			map_frames(scratch_, frames, frames, static_cast<f32>(top), spectra, scratch_.spectra_in, in_stride,
			           out_stride, count);
			band_spectra = scratch_.spectra_in.data();
		}
		// Synthesised twice, peak then quantise, into one frame of L1 scratch: holding a band's frames would cost
		// more in SDRAM traffic than the second inverse. Bins above top stay zero across the band's frames.
		const std::span<fft::Complex> bins = scratch_.bins.first((size / 2) + 1);
		std::ranges::fill(bins, fft::Complex{.r = 0.f, .i = 0.f});
		const std::span<f32> samples = scratch_.cycle.first(size);
		const auto synthesise = [&](uint32_t frame) {
			const f32* in = band_spectra + (static_cast<std::size_t>(frame) * band_stride);
			// The unscaled inverse makes x_n = Σ Re(2X_h e^(2πihn/N)): each amplitude halves into X_h.
#pragma clang loop vectorize(disable) interleave(disable) // a short unpack before an FFT: nothing to gain
			for (std::size_t h = 1; h <= top; ++h) {
				bins[h] = {.r = in[2 * h] * 0.5f, .i = in[(2 * h) + 1] * 0.5f};
			}
			transform->inverse(bins, samples);
		};
		f32 peak = 0.f;
		for (uint32_t j = 0; j < frames; ++j) {
			synthesise(j);
			peak = std::max(peak, peak_abs(samples));
		}
		if (peak <= kSilentPeak) {
			continue; // silent: zero samples, gain 0
		}
		peaks[b] = peak;
		const f32 to_q15 = 32767.f / peak;
		const std::size_t row = row_samples(b);
		int16_t* band = table.data() + band_offset(frames, b);
		for (uint32_t j = 0; j < frames; ++j) {
			int16_t* out = band + (j * row);
			synthesise(j);
			quantise(samples, to_q15, {out, size});
			out[size] = out[0];
		}
		if (frames == 1) {
			std::copy_n(band, row, band + row);
		}
	}
	const f32 loudest = *std::ranges::max_element(peaks);
	for (std::size_t b = 0; b < kSawBands; ++b) {
		gains[b] = loudest > 0.f ? (peaks[b] / loudest) * (32768.f / 32767.f) : 0.f;
	}
	return BuildError::NONE;
}

} // namespace deluge::dsp::fp::wavetable
