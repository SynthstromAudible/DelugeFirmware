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

// The float wavetable builder: sources from known Fourier series, so every band's samples are a double sum to compare
// with. Each band is that series truncated at the band's top harmonic, normalised so the loudest band peaks at 1.

#include "dsp/float/fft/real_fft.h"
#include "dsp/float/fft/twiddles.h"
#include "dsp/float/osc/saw_bands.h"
#include "dsp/float/wavetable/table.h"
#include "dsp/float/wavetable/table_builder.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cppspec.hpp>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <memory>
#include <numbers>
#include <random>
#include <vector>

#include "support/spec_main.h"

using namespace deluge::dsp;
using namespace deluge::dsp::fp;
using wavetable::BuildError;
using wavetable::Kind;
namespace ff = deluge::dsp::fp::fft;

#pragma clang fp contract(off) reassociate(off) reciprocal(off)

namespace {

/// A transform with its tables and scratch, built once per magnitude.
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

const ff::RealFft* transform_for(int32_t m) {
	static std::array<std::unique_ptr<Transform>, ff::kMaxMagnitude + 1> cache{};
	if (m < ff::kMinMagnitude || m > ff::kMaxMagnitude) {
		return nullptr;
	}
	if (!cache[m]) {
		cache[m] = std::make_unique<Transform>(m);
	}
	return cache[m]->fft.get();
}

const ff::RealFft* no_transform(int32_t /*m*/) {
	return nullptr;
}

/// A Fourier series: amplitude and phase per harmonic (index 0 unused), plus an offset.
struct Series {
	std::vector<double> amplitude;
	std::vector<double> phase;
	double offset = 0.0;

	[[nodiscard]] double at(double t, std::size_t top) const {
		double v = offset;
		for (std::size_t h = 1; h < amplitude.size() && h <= top; ++h) {
			v += amplitude[h] * std::sin((2.0 * std::numbers::pi * h * t) + phase[h]);
		}
		return v;
	}
};

/// Harmonics 1 … @p top at 1/h, seeded phases (cosines when @p cosines).
Series series(std::size_t top, uint32_t seed, bool cosines = false) {
	std::mt19937 rng{seed};
	std::uniform_real_distribution<double> d{0.0, 2.0 * std::numbers::pi};
	Series s;
	s.amplitude.assign(top + 1, 0.0);
	s.phase.assign(top + 1, 0.0);
	for (std::size_t h = 1; h <= top; ++h) {
		s.amplitude[h] = 1.0 / static_cast<double>(h);
		s.phase[h] = cosines ? std::numbers::pi / 2.0 : d(rng);
	}
	return s;
}

/// A built table and its gains.
struct Built {
	BuildError error = BuildError::NONE;
	uint32_t frames = 0;
	std::vector<int16_t> table;
	std::array<f32, kSawBands> gain{};

	[[nodiscard]] int16_t sample(std::size_t band, uint32_t row, std::size_t n) const {
		return table[wavetable::band_offset(frames, band) + (row * wavetable::row_samples(band)) + n];
	}
	[[nodiscard]] double value(std::size_t band, uint32_t row, std::size_t n) const {
		return sample(band, row, n) * 0x1p-15 * static_cast<double>(gain[band]);
	}
};

/// Builds a table of @p kind from @p frames, each sampled at @p cycle_size.
Built build(const std::vector<Series>& frames, int32_t cycle_size, Kind kind,
            wavetable::TransformFor transforms = transform_for) {
	const wavetable::Source source{.cycle_size = cycle_size, .cycles = static_cast<uint32_t>(frames.size())};
	Built out;
	out.error = wavetable::check(source);
	if (out.error != BuildError::NONE) {
		return out;
	}
	const wavetable::ScratchSizes sizes = wavetable::scratch_sizes(source, kind);
	std::vector<f32> spectra_in(sizes.spectra_in);
	std::vector<f32> spectra_out(sizes.spectra_out);
	std::vector<f32> weights(sizes.weights);
	std::vector<f32> cycle(sizes.cycle);
	std::vector<ff::Complex> bins(sizes.bins);
	wavetable::TableBuilder builder{
	    source,
	    kind,
	    {.spectra_in = spectra_in, .spectra_out = spectra_out, .weights = weights, .cycle = cycle, .bins = bins},
	    transforms};
	for (const Series& s : frames) {
		std::span<f32> in = builder.cycle_input();
		for (std::size_t n = 0; n < in.size(); ++n) {
			in[n] = static_cast<f32>(s.at(static_cast<double>(n) / cycle_size, 1u << 20));
		}
		out.error = builder.add_cycle();
		if (out.error != BuildError::NONE) {
			return out;
		}
	}
	out.frames = wavetable::frames_for(kind, source.cycles);
	out.table.assign(wavetable::table_samples(out.frames), 0);
	out.error = builder.finish(out.table, out.gain);
	return out;
}

/// The largest |built − reference| over every band, frame and sample, the reference each frame's series truncated at
/// the band's top harmonic and divided by the loudest band's peak.
double worst_band_error(const Built& built, const std::vector<Series>& frames) {
	std::array<double, kSawBands> peak{};
	for (std::size_t b = 0; b < kSawBands; ++b) {
		for (const Series& s : frames) {
			for (std::size_t n = 0; n < band_size(b); ++n) {
				peak[b] = std::max(peak[b],
				                   std::abs(s.at(static_cast<double>(n) / band_size(b), wavetable::top_harmonic(b))));
			}
		}
	}
	const double loudest = *std::max_element(peak.begin(), peak.end());
	double worst = 0.0;
	for (std::size_t b = 0; b < kSawBands; ++b) {
		for (uint32_t j = 0; j < frames.size(); ++j) {
			for (std::size_t n = 0; n < band_size(b); ++n) {
				const double want =
				    frames[j].at(static_cast<double>(n) / band_size(b), wavetable::top_harmonic(b)) / loudest;
				worst = std::max(worst, std::abs(built.value(b, j, n) - want));
			}
		}
	}
	return worst;
}

} // namespace

// clang-format off
describe float_wavetable_builder_spec_body("float wavetable builder", ${
	it("refuses what the loader refuses", _ {
		expect(static_cast<int>(wavetable::check({.cycle_size = 7, .cycles = 1}))).to_equal(static_cast<int>(BuildError::NOT_LOADABLE));
		expect(static_cast<int>(wavetable::check({.cycle_size = 600, .cycles = 2}))).to_equal(static_cast<int>(BuildError::NOT_LOADABLE));
		expect(static_cast<int>(wavetable::check({.cycle_size = 65537, .cycles = 1}))).to_equal(static_cast<int>(BuildError::NOT_LOADABLE));
		expect(static_cast<int>(wavetable::check({.cycle_size = 2048, .cycles = 0}))).to_equal(static_cast<int>(BuildError::NOT_LOADABLE));
		expect(static_cast<int>(wavetable::check({.cycle_size = 600, .cycles = 1}))).to_equal(static_cast<int>(BuildError::NONE));
		expect(static_cast<int>(wavetable::check({.cycle_size = 8, .cycles = 4}))).to_equal(static_cast<int>(BuildError::NONE));
		expect(static_cast<int>(wavetable::check({.cycle_size = 65536, .cycles = 1}))).to_equal(static_cast<int>(BuildError::NONE));
	});
	it("synthesises each band from its harmonics, scaled by its gain", _ {
		const std::vector<Series> frames{series(1023, 1), series(1023, 2), series(1023, 3), series(1023, 4)};
		const Built built = build(frames, 2048, Kind::PLAIN);
		expect(static_cast<int>(built.error)).to_equal(static_cast<int>(BuildError::NONE));
		expect(worst_band_error(built, frames)).to_be_less_than(0x1p-13);
	});
	it("maps each band's peak to full scale", _ {
		const std::vector<Series> frames{series(1023, 5), series(1023, 6)};
		const Built built = build(frames, 2048, Kind::PLAIN);
		f32 loudest = 0.f;
		for (std::size_t b = 0; b < kSawBands; ++b) {
			int peak = 0;
			for (uint32_t j = 0; j < 2; ++j) {
				for (std::size_t n = 0; n < band_size(b); ++n) {
					peak = std::max(peak, std::abs(static_cast<int>(built.sample(b, j, n))));
				}
			}
			expect(peak).to_equal(32767);
			loudest = std::max(loudest, built.gain[b]);
		}
		expect(loudest).to_equal(32768.f / 32767.f);
	});
	it("repeats sample 0 as each row's guard", _ {
		const Built built = build({series(200, 7), series(200, 8), series(200, 9)}, 2048, Kind::PLAIN);
		for (std::size_t b = 0; b < kSawBands; ++b) {
			for (uint32_t j = 0; j < 3; ++j) {
				expect(built.sample(b, j, band_size(b))).to_equal(built.sample(b, j, 0));
			}
		}
	});
	it("drops DC", _ {
		Series offset = series(300, 10);
		const Built plain = build({offset}, 2048, Kind::PLAIN);
		offset.offset = 0.5;
		const Built shifted = build({offset}, 2048, Kind::PLAIN);
		int worst = 0;
		for (std::size_t i = 0; i < plain.table.size(); ++i) {
			worst = std::max(worst, std::abs(plain.table[i] - shifted.table[i]));
		}
		expect(worst).to_be_less_than(2);
	});
	it("resamples a cycle that is not a power of two", _ {
		const std::vector<Series> frames{series(50, 11)};
		const Built built = build(frames, 600, Kind::PLAIN);
		expect(static_cast<int>(built.error)).to_equal(static_cast<int>(BuildError::NONE));
		expect(worst_band_error(built, frames)).to_be_less_than(0x1p-13);
	});
	it("keeps an 8-sample cycle's four harmonics", _ {
		const std::vector<Series> frames{series(4, 12, true)};
		const Built built = build(frames, 8, Kind::PLAIN);
		expect(static_cast<int>(built.error)).to_equal(static_cast<int>(BuildError::NONE));
		expect(worst_band_error(built, frames)).to_be_less_than(0x1p-13);
	});
	it("stays silent and finite on a silent or DC-only source", _ {
		Series dc;
		dc.amplitude.assign(2, 0.0);
		dc.phase.assign(2, 0.0);
		for (double offset : {0.0, 0.7}) {
			dc.offset = offset;
			const Built built = build({dc, dc}, 2048, Kind::PLAIN);
			expect(static_cast<int>(built.error)).to_equal(static_cast<int>(BuildError::NONE));
			for (f32 g : built.gain) {
				expect(g).to_equal(0.f);
			}
			expect(std::all_of(built.table.begin(), built.table.end(), [](int16_t s) { return s == 0; })).to_be_true();
		}
	});
	it("stores a single cycle twice", _ {
		const Built built = build({series(100, 13)}, 2048, Kind::PLAIN);
		for (std::size_t b = 0; b < kSawBands; ++b) {
			for (std::size_t n = 0; n < wavetable::row_samples(b); ++n) {
				expect(built.sample(b, 1, n)).to_equal(built.sample(b, 0, n));
			}
		}
	});
	it("reports a missing transform", _ {
		const Built built = build({series(10, 14)}, 2048, Kind::PLAIN, no_transform);
		expect(static_cast<int>(built.error)).to_equal(static_cast<int>(BuildError::NO_TRANSFORM));
	});
});
// clang-format on
DELUGE_SPEC(float_wavetable_builder_spec, float_wavetable_builder_spec_body)
