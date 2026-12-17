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

// fp::HalfbandDecimator: unity at DC, flat to 0.2 of its input rate, −74 dB from 0.3, equal to a convolution in
// double, and each lane equal to the scalar run.

#include "dsp/core/pack_f32.h"
#include "dsp/core/sample.h"
#include "dsp/float/filter/halfband.h"

#include <array>
#include <cmath>
#include <cstddef>
#include <numbers>
#include <span>
#include <vector>

#include "warp_spec_support.h"

#include "support/spec_main.h"
#include <cppspec.hpp>

using namespace deluge::dsp;

// The spec's own float arithmetic rounds as written, as the decimator's does, so its twin built with unsafe-math
// float flags (halfband_unsafe_math_spec) holds it to the same results.
#pragma clang fp contract(off) reassociate(off) reciprocal(off)

namespace {

/// A unit sine at @p freq (cycles per input sample), @p n input samples, in f32.
[[nodiscard]] std::vector<f32> sine(double freq, std::size_t n) {
	std::vector<f32> x(n);
	for (std::size_t i = 0; i < n; ++i) {
		x[i] = static_cast<f32>(std::sin(2.0 * std::numbers::pi * freq * static_cast<double>(i)));
	}
	return x;
}

/// @p x decimated by the scalar decimator, the first @p skip outputs dropped (the filter's fill).
[[nodiscard]] std::vector<f32> decimated(const std::vector<f32>& x, std::size_t skip) {
	fp::HalfbandDecimator<f32> d;
	std::vector<f32> y(x.size() / 2);
	d.decimate(x, y);
	return {y.begin() + static_cast<std::ptrdiff_t>(skip), y.end()};
}

} // namespace

// clang-format off
describe halfband_spec_body("half-band decimator", ${
	it("sums to one at DC", _ {
		const std::vector<f32> ones(400, 1.f);
		for (f32 y : decimated(ones, 24)) { expect(y).to_be_within(1e-6f).of(1.f); }
	});
	it("passes 0.2 of its input rate within 0.002 dB", _ {
		// 0.2 · 2000 = 400 whole cycles at the input; 0.4 of the output rate over 1000 outputs.
		const std::vector<f32> y = decimated(sine(0.2, 2048 + 2000), 1024);
		const std::vector<f32> window(y.begin(), y.begin() + 1000);
		expect(warp_spec::bin(window, 0.4)).to_be_within(2.4e-4).of(1.0);
	});
	it("attenuates 0.3 to 0.5 of its input rate by at least 74 dB", _ {
		for (double f : {0.3, 0.35, 0.4, 0.45, 0.49}) {
			const std::vector<f32> y = decimated(sine(f, 2048 + 2000), 1024);
			const std::vector<f32> window(y.begin(), y.begin() + 1000);
			const double folded = 1.0 - (2.0 * f); // where f lands at the output rate
			expect(warp_spec::bin(window, folded)).to_be_less_than(std::pow(10.0, -74.0 / 20.0));
		}
	});
	it("equals a convolution in double to 1e-6", _ {
		std::vector<f32> x(512);
		for (std::size_t i = 0; i < x.size(); ++i) {
			x[i] = static_cast<f32>(std::sin(0.37 * static_cast<double>((i * i) % 101)));
		}
		fp::HalfbandDecimator<f32> d;
		std::vector<f32> y(x.size() / 2);
		d.decimate(x, y);
		constexpr std::size_t kCentre = fp::kHalfbandLength / 2;
		std::vector<double> h(fp::kHalfbandLength, 0.0);
		h[kCentre] = 0.5;
		for (std::size_t k = 0; k < fp::kHalfbandTaps.size(); ++k) {
			h[kCentre - ((2 * k) + 1)] = fp::kHalfbandTaps[k];
			h[kCentre + ((2 * k) + 1)] = fp::kHalfbandTaps[k];
		}
		for (std::size_t m = 0; m < y.size(); ++m) {
			const std::size_t newest = (2 * m) + 1;
			double acc = 0.0;
			for (std::size_t j = 0; j < fp::kHalfbandLength && j <= newest; ++j) {
				acc += h[fp::kHalfbandLength - 1 - j] * static_cast<double>(x[newest - j]);
			}
			expect(static_cast<double>(y[m])).to_be_within(1e-6).of(acc);
		}
	});
	it("gives the same output, bit for bit, whatever the block sizes", _ {
		std::vector<f32> x(1024);
		for (std::size_t i = 0; i < x.size(); ++i) {
			x[i] = static_cast<f32>(std::sin(0.11 * static_cast<double>(i)) + 0.3 * std::sin(1.9 * static_cast<double>(i)));
		}
		fp::HalfbandDecimator<f32> whole;
		std::vector<f32> once(x.size() / 2);
		whole.decimate(x, once);
		// Blocks shorter than, equal to and longer than the history, in an uneven order.
		constexpr std::array<std::size_t, 9> kBlocks{2, 6, 46, 48, 94, 128, 256, 2, 442};
		fp::HalfbandDecimator<f32> chunked;
		std::vector<f32> pieces(x.size() / 2);
		std::size_t at = 0;
		for (std::size_t block : kBlocks) {
			chunked.decimate(std::span<const f32>{x}.subspan(at, block), std::span<f32>{pieces}.subspan(at / 2, block / 2));
			at += block;
		}
		expect(at).to_equal(x.size());
		for (std::size_t m = 0; m < once.size(); ++m) { expect(pieces[m]).to_equal(once[m]); }
	});
	it("computes each output as its window alone, bit for bit, in pairs or not", _ {
		std::vector<f32> x(600);
		for (std::size_t i = 0; i < x.size(); ++i) {
			x[i] = static_cast<f32>(std::sin(0.23 * static_cast<double>(i)) - 0.4 * std::sin(2.7 * static_cast<double>(i)));
		}
		// The input after the history's silence: output m's window starts at padded[2m + 1].
		std::vector<f32> padded(fp::kHalfbandHistory, 0.f);
		padded.insert(padded.end(), x.begin(), x.end());
		// Odd and even output counts, inside and past the stitched outputs.
		constexpr std::array<std::size_t, 6> kBlocks{2, 18, 44, 50, 94, 392};
		fp::HalfbandDecimator<f32> d;
		std::vector<f32> y(x.size() / 2);
		std::size_t at = 0;
		for (std::size_t block : kBlocks) {
			d.decimate(std::span<const f32>{x}.subspan(at, block), std::span<f32>{y}.subspan(at / 2, block / 2));
			at += block;
		}
		expect(at).to_equal(x.size());
		for (std::size_t m = 0; m < y.size(); ++m) {
			expect(y[m]).to_equal(fp::detail::halfband_window(padded.data() + (2 * m) + 1));
		}
	});
	it("runs every lane as the scalar decimator, bit for bit", _ {
		constexpr std::size_t kIn = 256;
		std::vector<Pack<f32, 4>> in(kIn);
		std::vector<std::vector<f32>> lanes(4, std::vector<f32>(kIn));
		for (std::size_t i = 0; i < kIn; ++i) {
			for (std::size_t l = 0; l < 4; ++l) {
				const auto v = static_cast<f32>(std::sin(0.01 * static_cast<double>((l + 1) * i)));
				lanes[l][i] = v;
				in[i].set(l, v);
			}
		}
		fp::HalfbandDecimator<Pack<f32, 4>> packed;
		std::vector<Pack<f32, 4>> out(kIn / 2);
		packed.decimate(in, out);
		for (std::size_t l = 0; l < 4; ++l) {
			fp::HalfbandDecimator<f32> scalar;
			std::vector<f32> y(kIn / 2);
			scalar.decimate(lanes[l], y);
			for (std::size_t m = 0; m < kIn / 2; ++m) { expect(out[m].get(l)).to_equal(y[m]); }
		}
	});
});
// clang-format on
DELUGE_SPEC(halfband_spec, halfband_spec_body)
