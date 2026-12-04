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

// dsp::fp::tan_pi: its accuracy against double tan over the filter's range, four lanes as four scalars, and the same
// bits on the host and the A9.

#include "dsp/core/pack_f32.h"
#include "dsp/float/math/lanes.h"

#include <array>
#include <bit>
#include <cmath>
#include <cppspec.hpp>
#include <cstdint>
#include <cstdlib>
#include <numbers>

#include "support/spec_main.h"

using namespace deluge::dsp;

#pragma clang fp contract(off) reassociate(off) reciprocal(off)

namespace {

/// @p n values log-spaced over [@p lo, @p hi].
template <class F>
void sweep(f32 lo, f32 hi, int n, const F& f) {
	const double step = std::log(static_cast<double>(hi) / static_cast<double>(lo)) / static_cast<double>(n - 1);
	for (int i = 0; i < n; ++i) {
		f(static_cast<f32>(static_cast<double>(lo) * std::exp(step * static_cast<double>(i))));
	}
}

/// fc values over [1/48000, 0.49]: a uniform sweep plus a dense one near the top, where tan is steep.
template <class F>
void cutoffs(const F& f) {
	for (int i = 0; i <= 200000; ++i) {
		f(std::max(1.f / 48000.f, 0.49f * static_cast<f32>(i) / 200000.f));
	}
	for (int i = 0; i <= 20000; ++i) {
		f(0.48f + (0.01f * static_cast<f32>(i) / 20000.f));
	}
	sweep(1.f / 48000.f, 0.01f, 20000, f);
}

[[nodiscard]] uint32_t mix(uint32_t h, f32 x) {
	return (h ^ std::bit_cast<uint32_t>(x)) * 0x01000193U;
}

[[nodiscard]] uint32_t digest() {
	uint32_t h = 2166136261U;
	for (int i = 1; i <= 4900; ++i) {
		h = mix(h, fp::tan_pi(static_cast<f32>(i) * 0.0001f));
	}
	return h;
}

} // namespace

// clang-format off
describe float_lanes_math_spec_body("lane maths", ${
	it("takes tan(pi fc) within 2^-20 relative over the filter's range, the top too", _ {
		double worst = 0.0;
		cutoffs([&](f32 fc) {
			const double want = std::tan(std::numbers::pi * static_cast<double>(fc));
			worst = std::max(worst, std::abs((static_cast<double>(fp::tan_pi(fc)) - want) / want));
		});
		expect(worst).to_be_less_than(0x1p-20);
	});
	it("gives four lanes what it gives four scalars, bit for bit", _ {
		std::size_t differ = 0;
		const auto check = [&](const std::array<f32, 4>& x, auto&& f) {
			const auto v = f(Pack<f32, 4>::load(x.data()));
			for (std::size_t k = 0; k < 4; ++k) {
				differ += std::bit_cast<uint32_t>(v.get(k)) != std::bit_cast<uint32_t>(f(x[k])) ? 1 : 0;
			}
		};
		for (int i = 1; i < 2000; ++i) {
			const f32 a = static_cast<f32>(i) * 0.000245f;
			const std::array<f32, 4> x{a, a * 0.3f + 0.1f, 0.49f - a * 0.5f, a * 0.77f + 0.2f};
			check(x, [](auto v) { return fp::tan_pi(v); });
		}
		expect(differ).to_equal(std::size_t{0});
	});
	it("gives the same bits on host and ARM", _ { expect(digest()).to_equal(2661898102U); });
});
// clang-format on
DELUGE_SPEC(float_lanes_math_spec, float_lanes_math_spec_body)
