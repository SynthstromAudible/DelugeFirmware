// fp::AllpassHalfbandDecimator at 4, 5 and 6 coefficients: unity at DC, flat to 0.2 of its input rate, its design's
// stopband from 0.3, the same output whatever the block sizes, and each lane equal to the scalar run.

#include "dsp/core/pack_f32.h"
#include "dsp/core/sample.h"
#include "dsp/float/filter/allpass_halfband.h"

#include <algorithm>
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

// The spec's own float arithmetic rounds as written, as the decimator's does.
#pragma clang fp contract(off) reassociate(off) reciprocal(off)

namespace {

/// A unit sine at @p freq (cycles per input sample), @p n input samples, in f32.
[[nodiscard]] std::vector<f32> sine(double freq, std::size_t n) {
	std::vector<f32> x(n);
	for (std::size_t i = 0; i < x.size(); ++i) {
		x[i] = static_cast<f32>(std::sin(2.0 * std::numbers::pi * freq * static_cast<double>(i)));
	}
	return x;
}

/// @p x decimated by the scalar N-coefficient decimator, the first @p skip outputs dropped (its settling).
template <std::size_t N>
[[nodiscard]] std::vector<f32> decimated(const std::vector<f32>& x, std::size_t skip) {
	fp::AllpassHalfbandDecimator<f32, N> d;
	std::vector<f32> y(x.size() / 2);
	d.decimate(x, y);
	return {y.begin() + static_cast<std::ptrdiff_t>(skip), y.end()};
}

/// The largest bin over 0.3 … 0.49 of the input rate, each sine's folded image measured at the output rate.
template <std::size_t N>
[[nodiscard]] double stopband_peak() {
	double peak = 0.0;
	for (double f : {0.3, 0.32, 0.35, 0.4, 0.45, 0.49}) {
		const std::vector<f32> y = decimated<N>(sine(f, 2048 + 2000), 1024);
		const std::vector<f32> window(y.begin(), y.begin() + 1000);
		peak = std::max(peak, warp_spec::bin(window, 1.0 - (2.0 * f)));
	}
	return peak;
}

/// @p x in blocks of @p blocks' sizes, as one stream.
template <class V, std::size_t N>
[[nodiscard]] std::vector<V> in_blocks(const std::vector<V>& x, std::span<const std::size_t> blocks) {
	fp::AllpassHalfbandDecimator<V, N> d;
	std::vector<V> y(x.size() / 2);
	std::size_t at = 0;
	for (std::size_t block : blocks) {
		d.decimate(std::span<const V>{x}.subspan(at, block), std::span<V>{y}.subspan(at / 2, block / 2));
		at += block;
	}
	return y;
}

template <std::size_t N>
void expect_lanes_are_scalar(auto& self) {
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
	fp::AllpassHalfbandDecimator<Pack<f32, 4>, N> packed;
	std::vector<Pack<f32, 4>> out(kIn / 2);
	packed.decimate(in, out);
	for (std::size_t l = 0; l < 4; ++l) {
		fp::AllpassHalfbandDecimator<f32, N> scalar;
		std::vector<f32> y(kIn / 2);
		scalar.decimate(lanes[l], y);
		for (std::size_t m = 0; m < kIn / 2; ++m) {
			expect(out[m].get(l)).to_equal(y[m]);
		}
	}
}

template <std::size_t N>
void expect_block_sizes_agree(auto& self) {
	std::vector<f32> x(1024);
	for (std::size_t i = 0; i < x.size(); ++i) {
		x[i] = static_cast<f32>(std::sin(0.11 * static_cast<double>(i)) + 0.3 * std::sin(1.9 * static_cast<double>(i)));
	}
	constexpr std::array<std::size_t, 1> kWhole{1024};
	constexpr std::array<std::size_t, 9> kBlocks{2, 6, 46, 48, 94, 128, 256, 2, 442};
	const std::vector<f32> once = in_blocks<f32, N>(x, kWhole);
	const std::vector<f32> pieces = in_blocks<f32, N>(x, kBlocks);
	for (std::size_t m = 0; m < once.size(); ++m) {
		expect(pieces[m]).to_equal(once[m]);
	}
}

} // namespace

// clang-format off
describe allpass_halfband_spec_body("allpass half-band decimator", ${
	it("sums to one at DC", _ {
		const std::vector<f32> ones(800, 1.f);
		for (f32 y : decimated<4>(ones, 200)) { expect(y).to_be_within(1e-6f).of(1.f); }
		for (f32 y : decimated<5>(ones, 200)) { expect(y).to_be_within(1e-6f).of(1.f); }
		for (f32 y : decimated<6>(ones, 200)) { expect(y).to_be_within(1e-6f).of(1.f); }
	});
	it("passes 0.2 of its input rate within 0.001 dB", _ {
		for (const std::vector<f32>& y : {decimated<4>(sine(0.2, 4048), 1024), decimated<5>(sine(0.2, 4048), 1024),
		                                  decimated<6>(sine(0.2, 4048), 1024)}) {
			const std::vector<f32> window(y.begin(), y.begin() + 1000);
			expect(warp_spec::bin(window, 0.4)).to_be_within(1.2e-4).of(1.0);
		}
	});
	it("attenuates 0.3 to 0.5 of its input rate as designed: 69, 86 and 103 dB", _ {
		expect(stopband_peak<4>()).to_be_less_than(std::pow(10.0, -69.0 / 20.0));
		expect(stopband_peak<5>()).to_be_less_than(std::pow(10.0, -86.0 / 20.0));
		expect(stopband_peak<6>()).to_be_less_than(std::pow(10.0, -103.0 / 20.0));
	});
	it("gives the same output, bit for bit, whatever the block sizes", _ {
		expect_block_sizes_agree<4>(self);
		expect_block_sizes_agree<5>(self);
		expect_block_sizes_agree<6>(self);
	});
	it("runs every lane as the scalar decimator, bit for bit", _ {
		expect_lanes_are_scalar<4>(self);
		expect_lanes_are_scalar<5>(self);
		expect_lanes_are_scalar<6>(self);
	});
});
// clang-format on
DELUGE_SPEC(allpass_halfband_spec, allpass_halfband_spec_body)
