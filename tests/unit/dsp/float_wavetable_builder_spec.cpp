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

#include "dsp/core/sample.h"
#include "dsp/float/fft/complex.h"
#include "dsp/float/fft/real_fft.h"
#include "dsp/float/fft/twiddles.h"
#include "dsp/float/osc/saw_bands.h"
#include "dsp/float/wavetable/build_transforms.h"
#include "dsp/float/wavetable/table.h"
#include "dsp/float/wavetable/table_builder.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <memory>
#include <numbers>
#include <random>
#include <span>
#include <vector>

#include "support/spec_main.h"
#include <cppspec.hpp>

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
	std::vector<f32> block(sizes.block);
	std::vector<f32> cycle(sizes.cycle);
	std::vector<ff::Complex> bins(sizes.bins);
	wavetable::TableBuilder builder{source,
	                                kind,
	                                {.spectra_in = spectra_in,
	                                 .spectra_out = spectra_out,
	                                 .weights = weights,
	                                 .block = block,
	                                 .cycle = cycle,
	                                 .bins = bins},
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

/// @p frames frames of one series scaled per frame by @p amplitude(j).
template <class F>
std::vector<Series> scaled(const Series& base, uint32_t frames, F amplitude) {
	std::vector<Series> out(frames, base);
	for (uint32_t j = 0; j < frames; ++j) {
		for (double& a : out[j].amplitude) {
			a *= amplitude(j);
		}
	}
	return out;
}

/// The largest |s/32767 − x/peak| over band 0 of every frame, x each expected frame's series and peak band 0's.
double worst_band0_shape_error(const Built& built, const std::vector<Series>& expected) {
	double peak = 0.0;
	for (const Series& s : expected) {
		for (std::size_t n = 0; n < 2048; ++n) {
			peak = std::max(peak, std::abs(s.at(n / 2048.0, 1023)));
		}
	}
	double worst = 0.0;
	for (uint32_t j = 0; j < expected.size(); ++j) {
		for (std::size_t n = 0; n < 2048; ++n) {
			const double want = expected[j].at(n / 2048.0, 1023) / peak;
			worst = std::max(worst, std::abs((built.sample(0, j, n) / 32767.0) - want));
		}
	}
	return worst;
}

/// Band @p band's sample @p n across a table's frames, as read.
std::vector<double> column(const Built& built, std::size_t band, std::size_t n) {
	std::vector<double> out(built.frames);
	for (uint32_t j = 0; j < built.frames; ++j) {
		out[j] = built.value(band, j, n);
	}
	return out;
}

/// The share of @p x's mirrored DCT-I energy above @p cycles cycles per unit frame range.
double dct_share_above(const std::vector<double>& x, double cycles) {
	const std::size_t n = x.size();
	double total = 0.0;
	double above = 0.0;
	for (std::size_t k = 0; k < n; ++k) {
		double a = 0.0;
		for (std::size_t j = 0; j < n; ++j) {
			const double w = (j == 0 || j == n - 1) ? 0.5 : 1.0;
			a += w * x[j] * std::cos(std::numbers::pi * k * j / (n - 1.0));
		}
		total += a * a;
		if (k / 2.0 > cycles) {
			above += a * a;
		}
	}
	return total > 0.0 ? above / total : 0.0;
}

/// The table of @p source (seeded cycles) and @p kind, built through @p transforms; empty when the build fails.
std::vector<int16_t> build_through(wavetable::Source source, Kind kind, wavetable::TransformFor transforms) {
	const wavetable::ScratchSizes sizes = wavetable::scratch_sizes(source, kind);
	std::vector<f32> spectra_in(sizes.spectra_in);
	std::vector<f32> spectra_out(sizes.spectra_out);
	std::vector<f32> weights(sizes.weights);
	std::vector<f32> block(sizes.block);
	std::vector<f32> cycle(sizes.cycle);
	std::vector<ff::Complex> bins(sizes.bins);
	wavetable::TableBuilder builder{source,
	                                kind,
	                                {.spectra_in = spectra_in,
	                                 .spectra_out = spectra_out,
	                                 .weights = weights,
	                                 .block = block,
	                                 .cycle = cycle,
	                                 .bins = bins},
	                                transforms};
	for (uint32_t j = 0; j < source.cycles; ++j) {
		const std::span<f32> in = builder.cycle_input();
		for (std::size_t n = 0; n < in.size(); ++n) {
			uint32_t h = (j * 0x85EBCA77U) ^ (static_cast<uint32_t>(n) * 0xC2B2AE3DU);
			h ^= h >> 16;
			h *= 0x85EBCA6BU;
			h ^= h >> 13;
			in[n] = static_cast<f32>(static_cast<int32_t>(h >> 8) - (1 << 23)) * 0x1p-24f;
		}
		if (builder.add_cycle() != BuildError::NONE) {
			return {};
		}
	}
	std::vector<int16_t> table(wavetable::table_samples(wavetable::frames_for(kind, source.cycles)));
	std::array<f32, kSawBands> gains{};
	if (builder.finish(table, gains) != BuildError::NONE) {
		return {};
	}
	return table;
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
		expect(static_cast<int>(wavetable::check({.cycle_size = 2048, .cycles = 1024}))).to_equal(static_cast<int>(BuildError::NONE));
		expect(static_cast<int>(wavetable::check({.cycle_size = 2048, .cycles = 1025}))).to_equal(static_cast<int>(BuildError::NOT_LOADABLE));
		expect(static_cast<int>(wavetable::check({.cycle_size = 8, .cycles = 2097152}))).to_equal(static_cast<int>(BuildError::NOT_LOADABLE));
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
	it("stays silent on a DC-only cycle that is not a power of two", _ {
		Series dc;
		dc.amplitude.assign(2, 0.0);
		dc.phase.assign(2, 0.0);
		dc.offset = 0.7;
		for (int32_t size : {600, 601}) {
			const Built built = build({dc}, size, Kind::PLAIN);
			expect(static_cast<int>(built.error)).to_equal(static_cast<int>(BuildError::NONE));
			for (f32 g : built.gain) {
				expect(g).to_equal(0.f);
			}
			expect(std::all_of(built.table.begin(), built.table.end(), [](int16_t s) { return s == 0; })).to_be_true();
		}
	});
	it("synthesises each band's frames independently", _ {
		const std::vector<Series> frames{series(3, 21), series(200, 22), series(3, 21), series(900, 23)};
		const Built built = build(frames, 2048, Kind::PLAIN);
		expect(static_cast<int>(built.error)).to_equal(static_cast<int>(BuildError::NONE));
		for (std::size_t n = 0; n < wavetable::row_samples(0); ++n) {
			expect(built.sample(0, 2, n)).to_equal(built.sample(0, 0, n));
		}
		expect(worst_band_error(built, frames)).to_be_less_than(0x1p-13);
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
	context("frame maps", _ {
		it("resamples more than 256 frames to 256", _ {
			const Series base = series(8, 20);
			const auto in = scaled(base, 300, [](uint32_t j) { return std::cos(std::numbers::pi * 3.0 * j / 299.0); });
			const Built built = build(in, 2048, Kind::PLAIN);
			expect(built.frames).to_equal(uint32_t{256});
			const auto want = scaled(base, 256, [](uint32_t j) { return std::cos(std::numbers::pi * 3.0 * j / 255.0); });
			expect(worst_band0_shape_error(built, want)).to_be_less_than(0x1p-12);
		});
		it("removes frame-axis content above 128 cycles when it resamples", _ {
			const Series a = series(8, 21);
			const Series b = series(8, 22);
			std::vector<Series> in;
			for (uint32_t j = 0; j < 300; ++j) {
				in.push_back((j % 2 == 0) ? a : b);
			}
			const Built built = build(in, 2048, Kind::PLAIN);
			const std::vector<double> x = column(built, 0, 0);
			double alternation = 0.0;
			for (std::size_t j = 1; j < x.size(); ++j) {
				alternation += (x[j] - x[j - 1]) * (x[j] - x[j - 1]);
			}
			alternation = std::sqrt(alternation / (x.size() - 1));
			const double input = std::abs(a.at(0.0, 1023) - b.at(0.0, 1023));
			expect(alternation).to_be_less_than(0.01 * input);
		});
		it("upsamples a small rotating table through its frames", _ {
			std::vector<Series> in;
			for (uint32_t j = 0; j < 8; ++j) {
				in.push_back(series(16, 30 + j));
			}
			const Built plain = build(in, 2048, Kind::PLAIN);
			const Built rotating = build(in, 2048, Kind::ROTATING);
			expect(rotating.frames).to_equal(uint32_t{64});
			double worst = 0.0;
			for (uint32_t j = 0; j < 8; ++j) {
				int peak_p = 0;
				int peak_r = 0;
				for (std::size_t n = 0; n < 2048; ++n) {
					peak_p = std::max(peak_p, std::abs(static_cast<int>(plain.sample(0, j, n))));
					peak_r = std::max(peak_r, std::abs(static_cast<int>(rotating.sample(0, 9 * j, n))));
				}
				for (std::size_t n = 0; n < 2048; ++n) {
					worst = std::max(worst, std::abs((static_cast<double>(rotating.sample(0, 9 * j, n)) / peak_r)
					                                 - (static_cast<double>(plain.sample(0, j, n)) / peak_p)));
				}
			}
			expect(worst).to_be_less_than(0x1p-13);
		});
		it("leaves a frame-smooth table nearly unchanged", _ {
			Series sine;
			sine.amplitude.assign(65, 0.0);
			sine.phase.assign(65, 0.0);
			sine.amplitude[1] = 1.0;
			const Series saw = series(64, 40, true);
			std::vector<Series> in;
			for (uint32_t j = 0; j < 64; ++j) {
				const double t = j / 63.0;
				Series f = saw;
				for (std::size_t h = 1; h <= 64; ++h) {
					f.amplitude[h] = (t * 0.5 * saw.amplitude[h]) + ((h == 1) ? (1.0 - t) : 0.0);
				}
				in.push_back(f);
			}
			const Built plain = build(in, 2048, Kind::PLAIN);
			const Built rotating = build(in, 2048, Kind::ROTATING);
			// Shape, not level: the tables normalise to their own loudest band, so fit out one overall scale first.
			double cross = 0.0;
			double square = 0.0;
			for (uint32_t j = 0; j < 64; ++j) {
				for (std::size_t n = 0; n < 2048; ++n) {
					cross += rotating.value(0, j, n) * plain.value(0, j, n);
					square += plain.value(0, j, n) * plain.value(0, j, n);
				}
			}
			const double scale = cross / square;
			for (uint32_t j = 0; j < 64; ++j) {
				double diff = 0.0;
				double power = 0.0;
				for (std::size_t n = 0; n < 2048; ++n) {
					const double p = scale * plain.value(0, j, n);
					diff += (rotating.value(0, j, n) - p) * (rotating.value(0, j, n) - p);
					power += p * p;
				}
				// The mirrored morph has a kink at each end, whose cosine series falls as 1/k²: the cut leaves 1–2 % there.
				const bool end = (j < 2 || j > 61);
				expect(std::sqrt(diff / power)).to_be_less_than(end ? 0.02 : 0.01);
			}
		});
		it("limits a sparse band's frame axis to its harmonics", _ {
			std::vector<Series> in;
			for (uint32_t j = 0; j < 64; ++j) {
				in.push_back(series(16, 50 + (j / 8)));
			}
			const Built rotating = build(in, 2048, Kind::ROTATING);
			expect(dct_share_above(column(rotating, 8, 0), 4.0)).to_be_less_than(1e-3);
		});
		it("builds a rotating single cycle as the plain one", _ {
			const Built plain = build({series(100, 60)}, 2048, Kind::PLAIN);
			const Built rotating = build({series(100, 60)}, 2048, Kind::ROTATING);
			expect(rotating.table.size()).to_equal(plain.table.size());
			for (std::size_t i = 0; i < plain.table.size(); ++i) {
				expect(rotating.table[i]).to_equal(plain.table[i]);
			}
			for (std::size_t b = 0; b < kSawBands; ++b) {
				expect(rotating.gain[b]).to_equal(plain.gain[b]);
			}
		});
	});
	context("build transforms", _ {
		it("serves every transform a build asks for, within its stated storage", _ {
			const std::array<wavetable::Source, 5> sources{wavetable::Source{.cycle_size = 8, .cycles = 1},
			                                               wavetable::Source{.cycle_size = 600, .cycles = 1},
			                                               wavetable::Source{.cycle_size = 2048, .cycles = 4},
			                                               wavetable::Source{.cycle_size = 65536, .cycles = 1},
			                                               wavetable::Source{.cycle_size = 64, .cycles = 300}};
			for (const wavetable::Source& source : sources) {
				for (const Kind kind : {Kind::PLAIN, Kind::ROTATING}) {
					std::vector<std::byte> storage(wavetable::BuildTransforms::storage_bytes(source, kind));
					wavetable::BuildTransforms arena{storage};
					const wavetable::BuildTransforms::Scope scope{arena};
					const std::vector<int16_t> got = build_through(source, kind, scope.function());
					const std::vector<int16_t> want = build_through(source, kind, transform_for);
					expect(got.size()).to_be_greater_than(std::size_t{0});
					expect(got).to_equal(want);
				}
			}
		});
		it("lays out a magnitude once", _ {
			std::vector<std::byte> storage(
			    wavetable::BuildTransforms::storage_bytes({.cycle_size = 2048, .cycles = 1}, Kind::PLAIN));
			wavetable::BuildTransforms arena{storage};
			const ff::RealFft* first = arena.get(11);
			expect(first).not_().to_equal(static_cast<const ff::RealFft*>(nullptr));
			expect(arena.get(11)).to_equal(first);
		});
	});
});
// clang-format on
DELUGE_SPEC(float_wavetable_builder_spec, float_wavetable_builder_spec_body)
