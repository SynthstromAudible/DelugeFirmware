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

// fp::QuadratureSine, MI's magic-circle sine: x and y a quarter period apart; the recurrence's invariant
// x² + y² + ε·x·y held over 10^7 samples; a drifted state renormalised by the next block; MI's pitch; every Poly
// lane equal to its Mono; NaN settings clamped; digests pinning both outputs.

#include "dsp/core/flush_to_zero.h"
#include "dsp/core/kernel.h"
#include "dsp/core/mono.h"
#include "dsp/core/poly.h"
#include "dsp/core/poly_kernel.h"
#include "dsp/core/sample.h"
#include "dsp/core/types.h"
#include "dsp/float/osc/quadrature_sine.h"

#include "float_kernel_records.h"
#include "reference_mi_macro.h"

#include <array>
#include <cmath>
#include <cstddef>
#include <limits>
#include <vector>

#include "macro_spec_helpers.h"
#include "support/matchers/value_matchers.h" // IWYU pragma: keep — host: use of undeclared identifier 'to_be_at_least'
#include "support/spec_main.h"
#include <cppspec.hpp>

using namespace deluge::dsp;
namespace ref = deluge::dsp::test::mi_macro_ref;
namespace macro = deluge::dsp::test::macro;
using Sine = fp::QuadratureSine;

#pragma clang fp contract(off) reassociate(off) reciprocal(off)

namespace {

/// Test-only event: replaces a lane's whole state.
void set_state(Sine::State& s, const Sine::State& to) {
	s = to;
}

/// The frequency of @p x in cycles per sample, from its first and last rising zero crossings (interpolated) after the
/// first 1024 samples, where the ramp in from the initial ε has settled.
[[nodiscard]] double measured_frequency(const std::vector<f32>& x) {
	double first = -1.0;
	double last = -1.0;
	std::size_t crossings = 0;
	for (std::size_t i = 1024; i < x.size(); ++i) {
		if (x[i - 1] < 0.f && x[i] >= 0.f) {
			const double t =
			    static_cast<double>(i - 1) + (static_cast<double>(-x[i - 1]) / static_cast<double>(x[i] - x[i - 1]));
			first = first < 0.0 ? t : first;
			last = t;
			++crossings;
		}
	}
	return static_cast<double>(crossings - 1) / (last - first);
}

} // namespace

// clang-format off
// NOLINTNEXTLINE(cert-err58-cpp,cppcoreguidelines-avoid-non-const-global-variables)
describe float_quadrature_sine_spec_body("fp::QuadratureSine", ${
	it("is a Poly-ready stereo-output generator", _ {
		expect(generator_kernel<Sine>).to_be_true();
		expect(stereo_output_kernel<Sine>).to_be_true();
		expect(poly_kernel<Sine>).to_be_true();
	});

	it("x and y are in quadrature", _ {
		fp::FlushToZero ftz;
		// The recurrence's y trails true quadrature by half a sample, so a quarter period's correlation is cos(πf):
		// at f = 1/256 that is 0.99992.
		Mono<Sine> sine{Sine::Settings{.frequency = 1.f / 256.f}};
		static_cast<void>(macro::render_stereo(sine, 256));
		const macro::StereoOut out = macro::render_stereo(sine, 4096);
		double xy = 0.0;
		double xx = 0.0;
		double yy = 0.0;
		for (std::size_t i = 0; i + 64 < out.left.size(); ++i) {
			const double y = out.right[i];
			const double x = out.left[i + 64];
			xy += x * y;
			xx += x * x;
			yy += y * y;
		}
		to_be_at_least(expect(xy / std::sqrt(xx * yy)), 0.999);
	});

#ifndef DSP_SPEC_ON_QEMU
	it("the invariant holds", _ {
		fp::FlushToZero ftz;
		for (const f32 f : {0.001f, 0.05f, 0.2f}) {
			Mono<Sine> sine{Sine::Settings{.frequency = f}};
			static_cast<void>(macro::render_stereo(sine, 128));
			const f32 e = sine.state().epsilon;
			const auto invariant = [e](f32 x, f32 y) {
				return (static_cast<double>(x) * x) + (static_cast<double>(y) * y) + (static_cast<double>(e) * x * y);
			};
			const double start = invariant(sine.state().x, sine.state().y);
			double worst = 0.0;
			for (std::size_t b = 0; b < 10'000'000 / 4096; ++b) {
				const macro::StereoOut out = macro::render_stereo(sine, 4096, 4096);
				worst = std::max(worst, std::fabs(invariant(out.left.back(), out.right.back()) - start));
			}
			to_be_at_most(expect(worst), 1e-3);
		}
	});
#endif

	it("renormalises a drifted state", _ {
		fp::FlushToZero ftz;
		Poly<Sine, 4> poly;
		for (std::size_t l = 0; l < 4; ++l) {
			poly.configure(l, {.frequency = 0.01f * static_cast<f32>(l + 1)});
		}
		Sine::State drifted = poly.state(2);
		drifted.x = 3.f;
		drifted.y = 0.f;
		poly.on<&set_state>(2, drifted);
		std::array<std::vector<f32>, 4> l{};
		std::array<std::vector<f32>, 4> r{};
		std::array<fp::Buffer, 4> ls{};
		std::array<fp::Buffer, 4> rs{};
		for (std::size_t i = 0; i < 4; ++i) {
			l[i].resize(64);
			r[i].resize(64);
			ls[i] = fp::Buffer{l[i]};
			rs[i] = fp::Buffer{r[i]};
		}
		poly.render_block(ls, rs);
		const Sine::State s = poly.state(2);
		const f32 norm = (s.x * s.x) + (s.y * s.y);
		to_be_at_least(expect(norm), 0.5f);
		to_be_at_most(expect(norm), 2.f);
		to_be_at_most(expect(std::fabs(l[2][0])), 1.5f);
		// A dead state (both zero) restarts at (1, 0) rather than dividing by zero.
		drifted.x = 0.f;
		poly.on<&set_state>(1, drifted);
		poly.render_block(ls, rs);
		expect(macro::bounded(l[1], 1.5f)).to_be_true();
		expect(macro::bounded(r[1], 1.5f)).to_be_true();
	});

#ifndef DSP_SPEC_ON_QEMU
	it("long tails stay finite", _ {
		fp::FlushToZero ftz;
		for (const f32 f : {1e-6f, 0.25f}) {
			Mono<Sine> sine{Sine::Settings{.frequency = f}};
			bool finite = true;
			for (std::size_t b = 0; b < 10'000'000 / 4096; ++b) {
				const macro::StereoOut out = macro::render_stereo(sine, 4096, 4096);
				finite = finite && macro::bounded(out.left, 2.f) && macro::bounded(out.right, 2.f);
			}
			expect(finite).to_be_true();
		}
	});
#endif

#ifndef DSP_SPEC_ON_QEMU
	it("sits at MI's pitch", _ {
		fp::FlushToZero ftz;
		for (const f32 f : {0.0005f, 0.01f, 0.1f}) {
			Mono<Sine> sine{Sine::Settings{.frequency = f}};
			const std::vector<f32> a = macro::render_stereo(sine, 480000).left;
			ref::FastSineOscillator reference{};
			reference.Init();
			std::vector<f32> b(480000);
			for (std::size_t i = 0; i < b.size(); i += 12) {
				reference.Render(f, b.data() + i, 12);
			}
			const double cents = 1200.0 * std::log2(measured_frequency(a) / measured_frequency(b));
			to_be_at_most(expect(std::fabs(cents)), 0.1);
		}
	});
#endif

	it("a Poly lane equals Mono", _ {
		const auto settings_for = [](std::size_t l, std::size_t b) {
			return Sine::Settings{.frequency = 0.002f + (0.05f * static_cast<f32>(l)) + (0.013f * static_cast<f32>(b))};
		};
		for (const std::size_t block : {128uz, 7uz}) {
			macro::expect_stereo_generator_lanes_equal_mono<Sine, 2>(self, settings_for, block);
			macro::expect_stereo_generator_lanes_equal_mono<Sine, 4>(self, settings_for, block);
		}
	});

	it("NaN settings clamp", _ {
		fp::FlushToZero ftz;
		Mono<Sine> nan{Sine::Settings{.frequency = std::numeric_limits<f32>::quiet_NaN()}};
		Mono<Sine> low{Sine::Settings{.frequency = 1e-6f}};
		const macro::StereoOut a = macro::render_stereo(nan, 1024);
		expect(macro::digest(a.left)).to_equal(macro::digest(macro::render_stereo(low, 1024).left));
		Mono<Sine> inf{Sine::Settings{.frequency = std::numeric_limits<f32>::infinity()}};
		const macro::StereoOut b = macro::render_stereo(inf, 1024);
		expect(macro::bounded(b.left, 2.f)).to_be_true();
		expect(macro::bounded(b.right, 2.f)).to_be_true();
	});

	it("matches its digest records", _ {
		fp::FlushToZero ftz;
		Mono<Sine> sine{Sine::Settings{.frequency = 0.0123f}};
		macro::StereoOut out = macro::render_stereo(sine, 512);
		sine.configure({.frequency = 0.087f});
		const macro::StereoOut more = macro::render_stereo(sine, 512, 100);
		out.left.insert(out.left.end(), more.left.begin(), more.left.end());
		out.right.insert(out.right.end(), more.right.begin(), more.right.end());
		expect(macro::digest(out.left)).to_equal(records::kQuadratureX);
		expect(macro::digest(out.right)).to_equal(records::kQuadratureY);
	});
});
// clang-format on

DELUGE_SPEC(float_quadrature_sine_spec, float_quadrature_sine_spec_body)
