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

// fp::Grainlet and fp::ZOscillator, MI's formant carriers reset on a master phase: from a matched start each follows
// MI sample by sample (and, on the host, its spectral envelope and alias floor); the reset BLEP removes the reset's
// step; every Poly lane equals its Mono; NaN settings clamp; digests pin the outputs.

#include "dsp/core/flush_to_zero.h"
#include "dsp/core/kernel.h"
#include "dsp/core/mono.h"
#include "dsp/core/poly_kernel.h"
#include "dsp/core/sample.h"
#include "dsp/float/osc/grainlet.h"
#include "dsp/float/osc/z_oscillator.h"

#include "float_kernel_records.h"
#include "reference_mi_macro.h"
#include "spectrum.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <limits>
#include <span>
#include <vector>

#include "macro_spec_helpers.h"
#include "support/matchers/value_matchers.h" // IWYU pragma: keep — host: use of undeclared identifier 'to_be_at_most'
#include "support/spec_main.h"
#include <cppspec.hpp>

using namespace deluge::dsp;
namespace ref = deluge::dsp::test::mi_macro_ref;
namespace spectrum = deluge::dsp::test::spectrum;
namespace macro = deluge::dsp::test::macro;

#pragma clang fp contract(off) reassociate(off) reciprocal(off)

namespace {

constexpr std::size_t kN = 8192;
constexpr f32 kCarrier = 19.f / static_cast<f32>(kN); // 111.3 Hz at 48 kHz, on a whole bin

void set_grainlet(fp::Grainlet::State& s, const fp::Grainlet::State& to) {
	s = to;
}
void set_z(fp::ZOscillator::State& s, const fp::ZOscillator::State& to) {
	s = to;
}

[[nodiscard]] f32 worst_difference(const std::vector<f32>& a, const std::vector<f32>& b) {
	f32 worst = 0.f;
	for (std::size_t i = 0; i < a.size(); ++i) {
		worst = std::max(worst, std::fabs(a[i] - b[i]));
	}
	return worst;
}

/// Ours and MI's spectral envelopes agree: third-octave bands from 50 Hz that MI puts above −60 dBFS within
/// 1 dB, and the alias floors (in dBFS) within 3 dB.
void expect_same_envelope(auto& self, const std::vector<f32>& a, const std::vector<f32>& b) {
	const std::vector<double> ma = spectrum::magnitude_spectrum(a);
	const std::vector<double> mb = spectrum::magnitude_spectrum(b);
	for (double lo = 50.0; lo < 20000.0; lo *= std::pow(2.0, 1.0 / 3.0)) {
		const auto from = static_cast<std::size_t>(lo * static_cast<double>(kN) / 48000.0);
		const auto to = static_cast<std::size_t>(lo * std::pow(2.0, 1.0 / 3.0) * static_cast<double>(kN) / 48000.0) + 1;
		const double lb = spectrum::band_db(mb, from, to);
		if (lb > -60.0) {
			expect(std::fabs(spectrum::band_db(ma, from, to) - lb)).to_be_less_than(1.0);
		}
	}
	const double f0_bins = 19.0;
	const double alias_a = spectrum::alias_floor_db(ma, f0_bins) + spectrum::harmonic_db(ma, f0_bins, 1);
	const double alias_b = spectrum::alias_floor_db(mb, f0_bins) + spectrum::harmonic_db(mb, f0_bins, 1);
	if (alias_b > -100.0) {
		expect(std::fabs(alias_a - alias_b)).to_be_less_than(3.0);
	}
}

} // namespace

// clang-format off
// NOLINTNEXTLINE(cert-err58-cpp,cppcoreguidelines-avoid-non-const-global-variables)
describe float_grain_oscillators_spec_body("fp::Grainlet and fp::ZOscillator", ${
	it("are Poly-ready generators", _ {
		expect(generator_kernel<fp::Grainlet>).to_be_true();
		expect(poly_kernel<fp::Grainlet>).to_be_true();
		expect(generator_kernel<fp::ZOscillator>).to_be_true();
		expect(poly_kernel<fp::ZOscillator>).to_be_true();
	});

	it("Grainlet follows MI", _ {
		fp::FlushToZero ftz;
		for (const f32 formant_hz : {500.f, 2000.f}) {
			for (const f32 shape : {0.f, 0.5f, 1.f}) {
				for (const f32 bleed : {0.f, 1.f}) {
					const f32 formant = formant_hz / 48000.f;
					Mono<fp::Grainlet> ours{{.carrier_frequency = kCarrier, .formant_frequency = formant, .carrier_shape = shape, .carrier_bleed = bleed}};
					fp::Grainlet::State start{};
					start.carrier_frequency = kCarrier;
					start.formant_frequency = formant;
					start.carrier_shape = shape;
					start.carrier_bleed = bleed;
					ours.on<&set_grainlet>(start);
					const std::vector<f32> a = macro::render(ours, kN, 12);
					ref::GrainletOscillator reference{};
					reference.SetState(0.f, 0.f, 0.f, kCarrier, formant, shape, bleed);
					std::vector<f32> b(kN);
					for (std::size_t i = 0; i < kN; i += 12) {
						reference.Render(kCarrier, formant, shape, bleed, b.data() + i, std::min<std::size_t>(12, kN - i));
					}
					to_be_at_most(expect(worst_difference(a, b)), 5e-4f);
#ifndef DSP_SPEC_ON_QEMU
					expect_same_envelope(self, a, b);
#endif
				}
			}
		}
	});

	it("ZOscillator follows MI", _ {
		fp::FlushToZero ftz;
		for (const f32 formant_hz : {500.f, 2000.f}) {
			for (const f32 shape : {0.f, 0.5f, 1.f}) {
				for (const f32 mode : {0.f, 0.5f, 1.f}) {
					const f32 formant = formant_hz / 48000.f;
					Mono<fp::ZOscillator> ours{{.carrier_frequency = kCarrier, .formant_frequency = formant, .carrier_shape = shape, .mode = mode}};
					fp::ZOscillator::State start{};
					start.carrier_frequency = kCarrier;
					start.formant_frequency = formant;
					start.carrier_shape = shape;
					start.mode = mode;
					ours.on<&set_z>(start);
					const std::vector<f32> a = macro::render(ours, kN, 12);
					ref::ZOscillator reference{};
					reference.SetState(0.f, 0.f, 0.f, 0.f, kCarrier, formant, shape, mode);
					std::vector<f32> b(kN);
					for (std::size_t i = 0; i < kN; i += 12) {
						reference.Render(kCarrier, formant, shape, mode, b.data() + i, std::min<std::size_t>(12, kN - i));
					}
					to_be_at_most(expect(worst_difference(a, b)), 5e-4f);
#ifndef DSP_SPEC_ON_QEMU
					expect_same_envelope(self, a, b);
#endif
				}
			}
		}
	});

	it("the reset BLEP removes the step", _ {
		fp::FlushToZero ftz;
		const auto settled_step = [](const std::vector<f32>& x) {
			return macro::largest_step(std::span<const f32>{x}.subspan(256));
		};
		for (const f32 shape : {0.f, 0.5f, 1.f}) {
			// The grainlet's only discontinuity is the reset, a jump of up to 1 without its BLEP.
			Mono<fp::Grainlet> grainlet{{.carrier_frequency = 0.0021f, .formant_frequency = 0.05f, .carrier_shape = shape, .carrier_bleed = 0.f}};
			to_be_at_most(expect(settled_step(macro::render(grainlet, 8192))), 0.5f);
			// Z's contour (shape < 0.5) steps at the carrier's midpoint, which MI leaves uncorrected too: its largest
			// step is MI's own.
			Mono<fp::ZOscillator> z{{.carrier_frequency = 0.0021f, .formant_frequency = 0.05f, .carrier_shape = shape, .mode = 0.f}};
			ref::ZOscillator reference{};
			reference.Init();
			std::vector<f32> b(8192);
			for (std::size_t i = 0; i < b.size(); i += 12) {
				reference.Render(0.0021f, 0.05f, shape, 0.f, b.data() + i, std::min<std::size_t>(12, b.size() - i));
			}
			to_be_at_most(expect(std::fabs(settled_step(macro::render(z, 8192)) - settled_step(b))), 0.01f * settled_step(b));
		}
	});

	it("a Poly lane equals Mono", _ {
		const auto grainlet_for = [](std::size_t l, std::size_t b) {
			const f32 lf = static_cast<f32>(l);
			const f32 bf = static_cast<f32>(b);
			return fp::Grainlet::Settings{.carrier_frequency = 0.002f + (0.01f * lf) + (0.003f * bf),
			                              .formant_frequency = 0.01f + (0.04f * lf),
			                              .carrier_shape = 0.1f + (0.25f * lf) + (0.1f * bf),
			                              .carrier_bleed = 0.3f * lf};
		};
		const auto z_for = [](std::size_t l, std::size_t b) {
			const f32 lf = static_cast<f32>(l);
			const f32 bf = static_cast<f32>(b);
			return fp::ZOscillator::Settings{.carrier_frequency = 0.002f + (0.01f * lf) + (0.003f * bf),
			                                 .formant_frequency = 0.01f + (0.04f * lf),
			                                 .carrier_shape = 0.1f + (0.25f * lf) + (0.1f * bf),
			                                 .mode = 0.2f + (0.3f * lf) - (0.05f * bf)};
		};
		for (const std::size_t block : {128uz, 7uz}) {
			macro::expect_generator_lanes_equal_mono<fp::Grainlet, 2>(self, grainlet_for, block);
			macro::expect_generator_lanes_equal_mono<fp::Grainlet, 4>(self, grainlet_for, block);
			macro::expect_generator_lanes_equal_mono<fp::ZOscillator, 2>(self, z_for, block);
			macro::expect_generator_lanes_equal_mono<fp::ZOscillator, 4>(self, z_for, block);
		}
	});

	it("NaN settings clamp", _ {
		fp::FlushToZero ftz;
		constexpr f32 kNaN = std::numeric_limits<f32>::quiet_NaN();
		constexpr f32 kInf = std::numeric_limits<f32>::infinity();
		Mono<fp::Grainlet> g_nan{{kNaN, kNaN, kNaN, kNaN}};
		Mono<fp::Grainlet> g_low{{1e-6f, 1e-6f, 0.f, 0.f}};
		expect(macro::digest(macro::render(g_nan, 1024))).to_equal(macro::digest(macro::render(g_low, 1024)));
		Mono<fp::Grainlet> g_inf{{kInf, kInf, kInf, kInf}};
		expect(macro::bounded(macro::render(g_inf, 1024), 2.f)).to_be_true();
		Mono<fp::ZOscillator> z_nan{{kNaN, kNaN, kNaN, kNaN}};
		Mono<fp::ZOscillator> z_low{{1e-6f, 1e-6f, 0.f, 0.f}};
		expect(macro::digest(macro::render(z_nan, 1024))).to_equal(macro::digest(macro::render(z_low, 1024)));
		Mono<fp::ZOscillator> z_inf{{kInf, kInf, kInf, kInf}};
		expect(macro::bounded(macro::render(z_inf, 1024), 4.f)).to_be_true();
	});

	it("matches its digest records", _ {
		fp::FlushToZero ftz;
		Mono<fp::Grainlet> g{{.carrier_frequency = 0.0049f, .formant_frequency = 0.031f, .carrier_shape = 0.4f, .carrier_bleed = 0.3f}};
		std::vector<f32> a = macro::render(g, 512);
		g.configure({.carrier_frequency = 0.011f, .formant_frequency = 0.07f, .carrier_shape = 0.9f, .carrier_bleed = 0.f});
		const std::vector<f32> a2 = macro::render(g, 512, 100);
		a.insert(a.end(), a2.begin(), a2.end());
		expect(macro::digest(a)).to_equal(records::kGrainlet);
		Mono<fp::ZOscillator> z{{.carrier_frequency = 0.0049f, .formant_frequency = 0.031f, .carrier_shape = 0.4f, .mode = 0.3f}};
		std::vector<f32> b = macro::render(z, 512);
		z.configure({.carrier_frequency = 0.011f, .formant_frequency = 0.07f, .carrier_shape = 0.9f, .mode = 0.8f});
		const std::vector<f32> b2 = macro::render(z, 512, 100);
		b.insert(b.end(), b2.begin(), b2.end());
		expect(macro::digest(b)).to_equal(records::kZOscillator);
	});
});
// clang-format on

DELUGE_SPEC(float_grain_oscillators_spec, float_grain_oscillators_spec_body)
