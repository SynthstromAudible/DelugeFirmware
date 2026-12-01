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

// Built float wavetables for specs: T1's TableBuilder over seeded series, with the transforms it needs, cached.

#include "dsp/float/fft/real_fft.h"
#include "dsp/float/fft/twiddles.h"
#include "dsp/float/wavetable/table.h"
#include "dsp/float/wavetable/table_builder.h"

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <numbers>
#include <random>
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

/// The default source: per frame, harmonics 1…top at 1/h with seeded phases.
inline double seeded_series(uint32_t j, uint32_t /*frames*/, std::size_t n, uint32_t seed, std::size_t top) {
	std::mt19937 rng{seed + (j * 7919U)};
	std::uniform_real_distribution<double> d{0.0, 2.0 * std::numbers::pi};
	double v = 0.0;
	for (std::size_t h = 1; h <= top; ++h) {
		v += std::sin((2.0 * std::numbers::pi * static_cast<double>(h * n) / 2048.0) + d(rng)) / static_cast<double>(h);
	}
	return v * 0.4;
}

/// A @p kind table of @p frames 2048-sample cycles from @p source.
inline Table build(uint32_t frames, uint32_t seed, wt::Kind kind = wt::Kind::PLAIN, std::size_t top = 32,
                   Source source = seeded_series) {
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

} // namespace wavetable_tables
