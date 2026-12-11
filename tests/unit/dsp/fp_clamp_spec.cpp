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

// The float library's NaN-safe clamp: a value held to a range, NaN taking the range's low end.
#include "dsp/float/math/clamp.h"

#include <cmath>
#include <cppspec.hpp>
#include <limits>

#include "support/spec_main.h"

namespace {
using deluge::dsp::fp::clamp_nan_low;

// clang-format off
describe fp_clamp_spec_body("clamp_nan_low", ${
	it("gives NaN the low end", _ {
		expect(clamp_nan_low(std::numeric_limits<float>::quiet_NaN(), 0.5F, 2.F)).to_equal(0.5F);
		expect(clamp_nan_low(std::numeric_limits<double>::quiet_NaN(), 0.5, 2.0)).to_equal(0.5);
	});
	it("holds a value below the range to its low end and above it to its high end", _ {
		expect(clamp_nan_low(0.1F, 0.5F, 2.F)).to_equal(0.5F);
		expect(clamp_nan_low(3.F, 0.5F, 2.F)).to_equal(2.F);
	});
	it("passes a value inside the range through", _ {
		expect(clamp_nan_low(1.25, 0.5, 2.0)).to_equal(1.25);
	});
	it("takes an infinity to the end it is past, the largest float among them", _ {
		expect(clamp_nan_low(-std::numeric_limits<float>::infinity(), 0.F, 1.F)).to_equal(0.F);
		expect(clamp_nan_low(std::numeric_limits<float>::infinity(), 1.F, std::numeric_limits<float>::max()))
		    .to_equal(std::numeric_limits<float>::max());
		expect(clamp_nan_low(std::numeric_limits<double>::infinity(), 0.0, 2.0)).to_equal(2.0);
	});
	it("keeps a positive zero at a negative-zero low end, as std::clamp does", _ {
		expect(std::signbit(clamp_nan_low(0.F, -0.F, 1.F))).to_equal(false);
	});
	it("keeps a negative zero at a zero low end, as std::clamp does", _ {
		expect(std::signbit(clamp_nan_low(-0.F, 0.F, 1.F))).to_equal(true);
	});
});
// clang-format on

} // namespace

DELUGE_SPEC(fp_clamp_spec, fp_clamp_spec_body)
