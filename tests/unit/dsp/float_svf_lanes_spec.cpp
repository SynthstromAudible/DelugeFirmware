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

// The float SVF's coefficients over lanes: their accuracy against double over the filter's range, four lanes as four
// scalars, and the same bits on the host and the A9.

#include "dsp/core/pack_f32.h"
#include "dsp/core/sample.h"
#include "dsp/float/filter/svf.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <numbers>

#include "support/spec_main.h"
#include <cppspec.hpp>

using namespace deluge::dsp;

#pragma clang fp contract(off) reassociate(off) reciprocal(off)

namespace {

/// The distance in ulps between two floats of one sign.
[[nodiscard]] int64_t ulps(f32 a, f32 b) {
	return std::llabs(static_cast<int64_t>(std::bit_cast<int32_t>(a))
	                  - static_cast<int64_t>(std::bit_cast<int32_t>(b)));
}

[[nodiscard]] uint32_t mix(uint32_t h, f32 x) {
	return (h ^ std::bit_cast<uint32_t>(x)) * 0x01000193U;
}

[[nodiscard]] uint32_t digest() {
	uint32_t h = 2166136261U;
	for (int i = 1; i <= 4900; ++i) {
		const auto c = fp::Svf::coefficients(fp::Svf::Settings{.cutoff = static_cast<f32>(i) * 0.0001f, .q = 2.f});
		h = mix(mix(mix(h, c.k), c.a1), c.a3);
	}
	return h;
}

} // namespace

// clang-format off
describe float_svf_lanes_spec_body("float SVF over lanes", ${
	// Measured 2026-12-04: g within 4 ulps of double tan, the coefficients within 7 (a3: three roundings on g's)
	it("builds the SVF's coefficients within 8 ulps of double, four lanes as four scalars", _ {
		int64_t worst = 0;
		std::size_t differ = 0;
		for (int i = 0; i <= 400; ++i) {
			const f32 fc = std::max(1.f / 48000.f, 0.49f * static_cast<f32>(i) / 400.f);
			for (const f32 q : {0.5f, 0.70710678f, 1.3f, 4.f, 12.f, 40.f}) {
				const auto c = fp::Svf::coefficients(fp::Svf::Settings{.cutoff = fc, .q = q});
				const double g = std::tan(std::numbers::pi * static_cast<double>(fc));
				const double k = 1.0 / static_cast<double>(q);
				const double a1 = 1.0 / (1.0 + (g * (g + k)));
				worst = std::max({worst, ulps(c.k, static_cast<f32>(k)), ulps(c.a1, static_cast<f32>(a1)),
				                  ulps(c.a2, static_cast<f32>(g * a1)), ulps(c.a3, static_cast<f32>(g * g * a1))});
				const std::array<f32, 4> fcs{fc, std::max(1.f / 48000.f, fc * 0.5f), 0.49f - (fc * 0.5f), 0.1f};
				const std::array<f32, 4> qs{q, 0.7f, q * 0.5f + 0.5f, 3.f};
				const auto lanes = fp::Svf::coefficients(fp::Svf::SettingsT<Pack<f32, 4>>{
				    .cutoff = Pack<f32, 4>::load(fcs.data()), .q = Pack<f32, 4>::load(qs.data())});
				for (std::size_t l = 0; l < 4; ++l) {
					const auto one = fp::Svf::coefficients(fp::Svf::Settings{.cutoff = fcs[l], .q = qs[l]});
					differ += std::bit_cast<uint32_t>(lanes.a1.get(l)) != std::bit_cast<uint32_t>(one.a1) ? 1 : 0;
					differ += std::bit_cast<uint32_t>(lanes.a2.get(l)) != std::bit_cast<uint32_t>(one.a2) ? 1 : 0;
					differ += std::bit_cast<uint32_t>(lanes.a3.get(l)) != std::bit_cast<uint32_t>(one.a3) ? 1 : 0;
					differ += std::bit_cast<uint32_t>(lanes.k.get(l)) != std::bit_cast<uint32_t>(one.k) ? 1 : 0;
				}
			}
		}
		expect(worst).to_be_less_than(int64_t{9});
		expect(differ).to_equal(std::size_t{0});
	});
	it("gives the same bits on host and ARM", _ { expect(digest()).to_equal(3873476087U); });
});
// clang-format on
DELUGE_SPEC(float_svf_lanes_spec, float_svf_lanes_spec_body)
