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

// The wavetable build's NEON peak and quantise: the largest magnitude, and rounding to int16 with the clamp at ±32767.

#include "dsp/core/sample.h"
#include "dsp/float/wavetable/quantise.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <random>
#include <vector>

#include "support/spec_main.h"
#include <cppspec.hpp>

using namespace deluge::dsp;
using namespace deluge::dsp::fp;

#pragma clang fp contract(off) reassociate(off) reciprocal(off)

namespace {

/// @p n seeded values in [−1, 1).
std::vector<f32> seeded(std::size_t n, uint32_t seed) {
	std::mt19937 rng{seed};
	std::uniform_real_distribution<float> d{-1.f, 1.f};
	std::vector<f32> out(n);
	for (f32& v : out) {
		v = d(rng);
	}
	return out;
}

} // namespace

// clang-format off
describe float_wavetable_quantise_spec_body("float wavetable quantise", ${
	it("finds the peak magnitude", _ {
		expect(wavetable::peak_abs(std::vector<f32>{0.25f, -0.75f, 0.5f})).to_equal(0.75f);
		expect(wavetable::peak_abs(std::vector<f32>(37, 0.f))).to_equal(0.f);
		expect(wavetable::peak_abs(std::vector<f32>{})).to_equal(0.f);
		const std::vector<f32> x = seeded(1001, 3U);
		f32 want = 0.f;
		for (f32 v : x) {
			want = std::max(want, std::fabs(v));
		}
		expect(wavetable::peak_abs(x)).to_equal(want);
	});
	it("rounds to nearest and clamps", _ {
		const std::vector<f32> x{0.f, 0.4f, 0.6f, -0.6f, 32767.0001f, -32767.0001f, 32767.6f, -32767.6f, 40000.f, -40000.f};
		const std::vector<int16_t> want{0, 0, 1, -1, 32767, -32767, 32767, -32767, 32767, -32767};
		std::vector<int16_t> got(x.size());
		wavetable::quantise(x, 1.f, got);
		for (std::size_t i = 0; i < x.size(); ++i) {
			expect(got[i]).to_equal(want[i]);
		}
	});
	it("rounds as lround away from ties, at any length", _ {
		for (std::size_t n : {std::size_t{8007}, std::size_t{10007}}) {
			const std::vector<f32> x = seeded(n, static_cast<uint32_t>(n));
			std::vector<int16_t> got(n);
			wavetable::quantise(x, 32767.f, got);
			int32_t worst_tie = 0;
			int32_t worst_other = 0;
			for (std::size_t i = 0; i < n; ++i) {
				const f32 v = x[i] * 32767.f;
				const auto diff = static_cast<int32_t>(std::abs(got[i] - std::lround(v)));
				const f32 frac = v - std::floor(v);
				if (std::fabs(frac - 0.5f) > 1e-3f) {
					worst_other = std::max(worst_other, diff);
				}
				else {
					worst_tie = std::max(worst_tie, diff);
				}
			}
			expect(worst_other).to_equal(0);
			expect(worst_tie).to_be_less_than(2);
		}
	});
});
// clang-format on
DELUGE_SPEC(float_wavetable_quantise_spec, float_wavetable_quantise_spec_body)
