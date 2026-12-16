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

// Built float wavetables for specs: T1's TableBuilder over seeded series, with the transforms it needs, cached. Its
// arithmetic rounds as written in every build (the unsafe-math twins include it too), so a table is the same table.

#include "dsp/core/sample.h"
#include "dsp/float/fft/complex.h"
#include "dsp/float/fft/real_fft.h"
#include "dsp/float/fft/twiddles.h"
#include "dsp/float/osc/saw_bands.h"
#include "dsp/float/wavetable/table.h"
#include "dsp/float/wavetable/table_builder.h"

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <numbers>
#include <random>
#include <span>
#include <tuple>
#include <vector>

namespace wavetable_tables {

namespace ff = deluge::dsp::fp::fft;
namespace wt = deluge::dsp::fp::wavetable;
using deluge::dsp::f32;

/// A transform with its tables and scratch.
struct Transform {
	std::vector<std::byte> storage;
	ff::Layout layout;
	std::unique_ptr<ff::RealFft> fft;
	explicit Transform(int32_t m) : storage(ff::storage_bytes(m)) {
		layout = ff::lay_out(storage, m);
		ff::factor(layout.twiddles);
		ff::generate_stage_twiddles(layout.twiddles);
		ff::generate_super_twiddles(layout.twiddles);
		fft = std::make_unique<ff::RealFft>(layout.twiddles, layout.scratch);
	}
};

/// The transform of 2^@p m points, built once.
inline const ff::RealFft* transform_for(int32_t m) {
	static std::array<std::unique_ptr<Transform>, ff::kMaxMagnitude + 1> cache{};
	if (m < ff::kMinMagnitude || m > ff::kMaxMagnitude) {
		return nullptr;
	}
	if (!cache[m]) {
		cache[m] = std::make_unique<Transform>(m);
	}
	return cache[m]->fft.get();
}

/// A built table: its samples and the view over them.
struct Table {
	std::vector<int16_t> samples;
	wt::View view{};
};

/// Cycle @p j of @p frames, sample @p n of 2048: harmonics 1…@p top at 1/h, each frame's phases seeded from @p seed.
using Source = double (*)(uint32_t j, uint32_t frames, std::size_t n, uint32_t seed, std::size_t top);

/// The default source: per frame, seeded noise from an integer hash (exact in every build's float flags, so a table is
/// the same bytes under the unsafe-math twins), band-limited by the build. @p top is unused.
inline double seeded_series(uint32_t j, uint32_t /*frames*/, std::size_t n, uint32_t seed, std::size_t /*top*/) {
	uint32_t h = (seed * 0x9E3779B1U) ^ (j * 0x85EBCA77U) ^ (static_cast<uint32_t>(n) * 0xC2B2AE3DU);
	h ^= h >> 16;
	h *= 0x85EBCA6BU;
	h ^= h >> 13;
	h *= 0xC2B2AE35U;
	h ^= h >> 16;
	return static_cast<double>(static_cast<int32_t>(h >> 8) - (1 << 23)) * 0x1p-24; // [−0.5, 0.5)
}

/// A @p kind table of @p frames 2048-sample cycles from @p source.
inline Table build(uint32_t frames, uint32_t seed, wt::Kind kind = wt::Kind::PLAIN, std::size_t top = 32,
                   Source source = seeded_series) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	const wt::Source s{.cycle_size = 2048, .cycles = frames};
	const wt::ScratchSizes sizes = wt::scratch_sizes(s, kind);
	std::vector<f32> spectra_in(sizes.spectra_in);
	std::vector<f32> spectra_out(sizes.spectra_out);
	std::vector<f32> weights(sizes.weights);
	std::vector<f32> block(sizes.block);
	std::vector<f32> cycle(sizes.cycle);
	std::vector<ff::Complex> bins(sizes.bins);
	wt::TableBuilder builder{s,
	                         kind,
	                         {.spectra_in = spectra_in,
	                          .spectra_out = spectra_out,
	                          .weights = weights,
	                          .block = block,
	                          .cycle = cycle,
	                          .bins = bins},
	                         transform_for};
	for (uint32_t j = 0; j < frames; ++j) {
		const std::span<f32> in = builder.cycle_input();
		for (std::size_t n = 0; n < in.size(); ++n) {
			in[n] = static_cast<f32>(source(j, frames, n, seed, top));
		}
		std::ignore = builder.add_cycle();
	}
	Table t;
	const uint32_t built = wt::frames_for(kind, frames);
	t.samples.assign(wt::table_samples(built), 0);
	std::ignore = builder.finish(t.samples, t.view.gain);
	t.view.samples = t.samples.data();
	t.view.frames = built;
	return t;
}

/// A table of @p frames written directly in the built layout: every band's every frame (a single cycle twice) seeded
/// int16 from an integer hash, its guard sample 0 again, and band b's gain 2^−(b mod 3). No build runs, so the bytes
/// are the same under every float flag (the unsafe-math twins rebuild the builder with the device's): for specs that
/// pin what the oscillator does with a table, not what the builder makes.
inline Table synthetic(uint32_t frames, uint32_t seed) {
	Table t;
	t.samples.assign(wt::table_samples(frames), 0);
	for (std::size_t b = 0; b < deluge::dsp::fp::kSawBands; ++b) {
		int16_t* band = t.samples.data() + wt::band_offset(frames, b);
		for (uint32_t j = 0; j < wt::stored_frames(frames); ++j) {
			int16_t* row = band + (j * wt::row_samples(b));
			for (std::size_t n = 0; n < deluge::dsp::fp::band_size(b); ++n) {
				uint32_t h = (seed * 0x9E3779B1U) ^ ((frames == 1 ? 0 : j) * 0x85EBCA77U)
				             ^ (static_cast<uint32_t>(b) * 0x27D4EB2FU) ^ (static_cast<uint32_t>(n) * 0xC2B2AE3DU);
				h ^= h >> 16;
				h *= 0x85EBCA6BU;
				h ^= h >> 13;
				row[n] = static_cast<int16_t>(h >> 16);
			}
			row[deluge::dsp::fp::band_size(b)] = row[0];
		}
		t.view.gain[b] = static_cast<f32>(1.0 / static_cast<double>(1U << (b % 3)));
	}
	t.view.samples = t.samples.data();
	t.view.frames = frames;
	return t;
}

/// A table whose every frame is constant: frame j holds round(0.9 · 32767 · j/(frames − 1)) in every band, gain 1. Read
/// at 90° and position 0.5 it is a saw of height 0.9 (y = u + ½), whatever the band.
inline Table ramp_frames(uint32_t frames) {
	Table t;
	t.samples.assign(wt::table_samples(frames), 0);
	for (std::size_t b = 0; b < deluge::dsp::fp::kSawBands; ++b) {
		int16_t* band = t.samples.data() + wt::band_offset(frames, b);
		for (uint32_t j = 0; j < wt::stored_frames(frames); ++j) {
			const auto v = static_cast<int16_t>(std::lround(0.9 * 32767.0 * j / static_cast<double>(frames - 1)));
			int16_t* row = band + (j * wt::row_samples(b));
			for (std::size_t n = 0; n <= deluge::dsp::fp::band_size(b); ++n) {
				row[n] = v;
			}
		}
		t.view.gain[b] = 1.f;
	}
	t.view.samples = t.samples.data();
	t.view.frames = frames;
	return t;
}

} // namespace wavetable_tables
