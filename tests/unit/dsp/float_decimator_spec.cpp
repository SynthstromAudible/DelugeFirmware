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

// fp::Decimator, MI's 2× and 4× decimation as a helper over V: the 4× FIR is MI's downsampler bit for bit and
// rejects above the new Nyquist as it does; the 2× average halves; each lane of a pack equals the scalar.

// The spec's arithmetic and the reference's round in their written order under every twin.
#include "dsp/core/sample.h"
#include <algorithm>
#include <array>
#pragma clang fp contract(off) reassociate(off) reciprocal(off)

#include "dsp/core/pack_f32.h"
#include "dsp/float/filter/decimator.h"

#include "reference_mi_macro.h"

#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <numbers>
#include <random>
#include <vector>

#include "support/matchers/value_matchers.h" // IWYU pragma: keep — host: use of undeclared identifier 'to_be_at_most'
#include "support/spec_main.h"
#include <cppspec.hpp>

using namespace deluge::dsp;
namespace ref = deluge::dsp::test::mi_macro_ref;
using Fir = fp::Decimator<4, fp::DecimatorMode::FIR, f32>;
using Average = fp::Decimator<2, fp::DecimatorMode::AVERAGE, f32>;

namespace {

[[nodiscard]] std::vector<f32> noise(std::size_t n, uint32_t seed) {
	std::mt19937 rng{seed};
	std::uniform_real_distribution<f32> d{-1.f, 1.f};
	std::vector<f32> v(n);
	for (f32& x : v) {
		x = d(rng);
	}
	return v;
}

/// The peak of a sine at @p f cycles per oversampled sample through @p decimate, after a settle.
template <class Decimate>
[[nodiscard]] double peak(double f, Decimate decimate) {
	double p = 0.0;
	for (std::size_t i = 0; i < 4096; ++i) {
		std::array<f32, 4> x{};
		for (std::size_t j = 0; j < 4; ++j) {
			x[j] = static_cast<f32>(std::sin(2.0 * std::numbers::pi * f * static_cast<double>((4 * i) + j)));
		}
		const f32 y = decimate(x);
		p = i > 64 ? std::max(p, std::fabs(static_cast<double>(y))) : p;
	}
	return p;
}

} // namespace

// clang-format off
// NOLINTNEXTLINE(cert-err58-cpp,cppcoreguidelines-avoid-non-const-global-variables)
describe float_decimator_spec_body("fp::Decimator", ${
	it("FIR matches MI's downsampler", _ {
		const std::vector<f32> in = noise(4 * 4096, 1);
		Fir ours{};
		ref::Downsampler theirs{};
		bool same = true;
		for (std::size_t i = 0; i < in.size(); i += 4) {
			for (std::size_t j = 0; j < 4; ++j) {
				ours.accumulate(j, in[i + j]);
				theirs.Accumulate(static_cast<int>(j), in[i + j]);
			}
			same = same && std::bit_cast<uint32_t>(ours.read()) == std::bit_cast<uint32_t>(theirs.Read());
		}
		expect(same).to_be_true();
	});

	it("FIR rejects above the new Nyquist", _ {
		const double ours = peak(0.3, [d = Fir{}](const std::array<f32, 4>& x) mutable {
			for (std::size_t j = 0; j < 4; ++j) {
				d.accumulate(j, x[j]);
			}
			return d.read();
		});
		const double theirs = peak(0.3, [d = ref::Downsampler{}](const std::array<f32, 4>& x) mutable {
			for (std::size_t j = 0; j < 4; ++j) {
				d.Accumulate(static_cast<int>(j), x[j]);
			}
			return d.Read();
		});
		const double passband = peak(0.01, [d = Fir{}](const std::array<f32, 4>& x) mutable {
			for (std::size_t j = 0; j < 4; ++j) {
				d.accumulate(j, x[j]);
			}
			return d.read();
		});
		to_be_at_most(expect(20.0 * std::log10(ours / passband)), (20.0 * std::log10(theirs / passband)) + 1.0);
		expect(ours).to_be_less_than(0.5 * passband);
	});

	it("AVERAGE halves", _ {
		Average d{};
		d.accumulate(0, 0.75f);
		d.accumulate(1, -0.25f);
		expect(d.read()).to_equal(0.25f);
		d.accumulate(0, 1.f);
		d.accumulate(1, 1.f);
		expect(d.read()).to_equal(1.f);
	});

	it("lanes equal scalar", _ {
		const std::vector<f32> in = noise(4 * 4 * 512, 2);
		std::array<Fir, 4> scalar{};
		fp::Decimator<4, fp::DecimatorMode::FIR, Pack<f32, 4>> packed{};
		std::array<Average, 4> scalar_avg{};
		fp::Decimator<2, fp::DecimatorMode::AVERAGE, Pack<f32, 4>> packed_avg{};
		bool same = true;
		for (std::size_t i = 0; i < in.size(); i += 16) {
			for (std::size_t j = 0; j < 4; ++j) {
				Pack<f32, 4> x{};
				for (std::size_t l = 0; l < 4; ++l) {
					x.set(l, in[i + (4 * l) + j]);
					scalar[l].accumulate(j, in[i + (4 * l) + j]);
				}
				packed.accumulate(j, x);
				if (j < 2) {
					packed_avg.accumulate(j, x);
					for (std::size_t l = 0; l < 4; ++l) {
						scalar_avg[l].accumulate(j, in[i + (4 * l) + j]);
					}
				}
			}
			const Pack<f32, 4> y = packed.read();
			const Pack<f32, 4> a = packed_avg.read();
			for (std::size_t l = 0; l < 4; ++l) {
				same = same && std::bit_cast<uint32_t>(y.get(l)) == std::bit_cast<uint32_t>(scalar[l].read());
				same = same && std::bit_cast<uint32_t>(a.get(l)) == std::bit_cast<uint32_t>(scalar_avg[l].read());
			}
		}
		expect(same).to_be_true();
	});
});
// clang-format on

DELUGE_SPEC(float_decimator_spec, float_decimator_spec_body)
