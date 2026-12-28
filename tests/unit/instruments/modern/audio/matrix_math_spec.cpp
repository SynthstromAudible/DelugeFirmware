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

// The modern matrix's numbers: its polynomials against the standard library's, its spaces and its cable shapes;
// a digest of a sweep pins every bit, the same on the host, the A9 and under the firmware's float flags.

#include "plugin/types/mod_space.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>

#include "support/spec_main.h"
#include <cppspec.hpp>
import deluge.dsp.core;
import deluge.dsp.vector;
import deluge.instruments.modern.audio.matrix;

namespace {

using deluge::dsp::f32;
namespace matrix = deluge::instruments::modern::audio::matrix;
using matrix::ModSpace;
using matrix::Polarity;

/// The largest |got / want − 1| of @p f against @p g over @p n points of [lo, hi].
template <class F, class G>
double worst_relative(F f, G g, double lo, double hi, int n) {
	double worst = 0.0;
	for (int i = 0; i <= n; ++i) {
		const auto x = static_cast<f32>(lo + ((hi - lo) * i / n));
		const double want = g(static_cast<double>(x));
		const double got = f(x);
		if (want != 0.0) {
			worst = std::max(worst, std::fabs((got / want) - 1.0));
		}
	}
	return worst;
}

/// FNV-1a over the bits of a sweep through every function.
uint32_t digest() {
	uint32_t h = 2166136261U;
	const auto mix = [&](f32 v) { h = (h ^ std::bit_cast<uint32_t>(v)) * 16777619U; };
	for (int i = 0; i < 4096; ++i) {
		const f32 t = static_cast<f32>(i) / 4096.f;
		mix(matrix::exp2((t * 20.f) - 10.f));
		mix(matrix::log2(0.001f + (t * 100.f)));
		mix(matrix::power(t, 0.25f + (t * 3.75f)));
		mix(matrix::sine(t));
		mix(matrix::root(t * 100.f));
		mix(matrix::shape((2.f * t) - 1.f, true, Polarity::Unipolar, true, matrix::curve_exponent((2.f * t) - 1.f)));
	}
	return h;
}

} // namespace

// clang-format off
describe matrix_math_spec_body("modern matrix numbers", ${
	it("raises 2 to a power within 3e-7, exactly at whole numbers", _ {
		expect(worst_relative([](f32 x) { return matrix::exp2(x); }, [](double x) { return std::exp2(x); }, -20.0, 20.0, 20000))
		    .to_be_less_than(3e-7);
		for (int n = -10; n <= 10; ++n) {
			expect(matrix::exp2(static_cast<f32>(n))).to_equal(std::ldexp(1.f, n));
		}
	});
	it("takes log2 within 3e-7 of the value's scale, exactly at powers of two", _ {
		double worst = 0.0;
		for (int i = 1; i <= 20000; ++i) {
			const double x = 0.0005 + (i * 0.001);
			worst = std::max(worst, static_cast<double>(std::fabs(matrix::log2(static_cast<f32>(x)) - std::log2(static_cast<f32>(x)))));
		}
		expect(worst).to_be_less_than(3e-7 * 16);
		for (int n = -10; n <= 10; ++n) {
			expect(matrix::log2(std::ldexp(1.f, n))).to_equal(static_cast<f32>(n));
		}
	});
	it("raises to a power, 0 to anything 0 and x to 1 itself", _ {
		expect(matrix::power(0.f, 2.f)).to_equal(0.f);
		expect(matrix::power(0.3f, 1.f)).to_equal(0.3f);
		expect(matrix::power(0.25f, 0.5f)).to_be_within(1e-6f).of(0.5f);
		expect(matrix::power(0.5f, 4.f)).to_be_within(1e-7f).of(0.0625f);
	});
	it("makes a sine within 1e-6, odd and exact at its zeros", _ {
		double worst = 0.0;
		for (int i = 0; i < 20000; ++i) {
			const double p = i / 20000.0;
			worst = std::max(worst, std::fabs(matrix::sine(static_cast<f32>(p)) - std::sin(2.0 * 3.14159265358979 * p)));
		}
		expect(worst).to_be_less_than(1e-6);
		expect(matrix::sine(0.f)).to_equal(0.f);
		expect(matrix::sine(0.5f)).to_equal(0.f);
		expect(matrix::sine(0.25f)).to_be_within(1e-6f).of(1.f);
		expect(matrix::sine(0.75f)).to_equal(-matrix::sine(0.25f));
	});
	it("maps a value into each space and back, clamped, with each space's span", _ {
		const matrix::Space linear{.kind = ModSpace::Linear, .min = -48.f, .max = 48.f};
		const matrix::Space log{.kind = ModSpace::Log, .min = 20.f, .max = 20000.f};
		const matrix::Space level{.kind = ModSpace::Level, .min = 0.f, .max = 1.f};
		expect(linear.to_value(linear.to_mod(12.f))).to_equal(12.f);
		expect(log.to_value(log.to_mod(1000.f))).to_be_within(1000.f * 1e-6f).of(1000.f);
		expect(level.to_value(level.to_mod(0.25f))).to_equal(0.25f);
		expect(linear.span()).to_equal(96.f);
		expect(log.span()).to_be_within(1e-5f).of(9.965784f);
		expect(level.span()).to_equal(1.f);
		expect(log.to_value(log.to_mod(1000.f) + 1.f)).to_be_within(2000.f * 1e-6f).of(2000.f); // an octave up
		expect(log.to_value(40.f)).to_equal(20000.f); // clamped
		expect(level.to_value(-0.5f)).to_equal(0.f);
		expect(level.to_value(0.5f)).to_equal(0.25f);
	});
	it("shapes a source by polarity, invert and curve", _ {
		const f32 straight = matrix::curve_exponent(0.f);
		expect(straight).to_equal(1.f);
		expect(matrix::shape(0.25f, false, Polarity::AsIs, false, straight)).to_equal(0.25f);
		expect(matrix::shape(0.25f, false, Polarity::Bipolar, false, straight)).to_equal(-0.5f);
		expect(matrix::shape(-0.5f, true, Polarity::Unipolar, false, straight)).to_equal(0.25f);
		expect(matrix::shape(0.25f, false, Polarity::AsIs, true, straight)).to_equal(0.75f);
		expect(matrix::shape(-0.5f, true, Polarity::AsIs, true, straight)).to_equal(0.5f);
		expect(matrix::curve_exponent(1.f)).to_equal(4.f);
		expect(matrix::curve_exponent(-1.f)).to_equal(0.25f);
		expect(matrix::shape(0.5f, false, Polarity::AsIs, false, 4.f)).to_be_within(1e-7f).of(0.0625f);
		expect(matrix::shape(-0.5f, true, Polarity::AsIs, false, 4.f)).to_be_within(1e-7f).of(-0.0625f);
		expect(matrix::shape(0.0625f, false, Polarity::AsIs, false, 0.25f)).to_be_within(1e-6f).of(0.5f);
		expect(matrix::shape(1.f, false, Polarity::AsIs, false, 4.f)).to_equal(1.f);
	});
	it("raises two over four lanes as the scalar does, bit for bit", _ {
		std::size_t differ = 0;
		for (int i = 0; i < 4000; ++i) {
			const f32 base = (static_cast<f32>(i) * 0.0731f) - 140.f;
			const std::array<f32, 4> x{base, base * 0.37f, -base * 0.11f, base + 0.5f};
			const auto v = matrix::exp2(deluge::dsp::Pack<f32, 4>::load(x.data()));
			for (std::size_t k = 0; k < 4; ++k) {
				differ += std::bit_cast<uint32_t>(v.get(k)) != std::bit_cast<uint32_t>(matrix::exp2(x[k])) ? 1 : 0;
			}
		}
		expect(differ).to_equal(std::size_t{0});
	});

	it("computes the same bits everywhere", _ {
		expect(digest()).to_equal(3504461183U);
	});
});
// clang-format on
DELUGE_SPEC(matrix_math_spec, matrix_math_spec_body)
