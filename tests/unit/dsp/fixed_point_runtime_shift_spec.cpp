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
#include "dsp/core/fixed_point_names.h"
#include "raw_words.h"
#include <cstddef>
#include <cstdint>
#include <vector>

#include "support/spec_main.h"
#include <cppspec.hpp>

using namespace deluge::dsp;

namespace {
// The edge words and a xorshift spread across the rest.
std::vector<int32_t> words() {
	std::vector<int32_t> w{INT32_MIN, INT32_MIN + 1, -2, -1, 0, 1, 2, INT32_MAX - 1, INT32_MAX};
	uint32_t s = 0x2468'ace1u;
	for (int i = 0; i < 4096; ++i) {
		s ^= s << 13;
		s ^= s >> 17;
		s ^= s << 5;
		w.push_back(static_cast<int32_t>(s));
	}
	return w;
}

std::size_t shr_mismatches() {
	std::size_t bad = 0;
	for (const int32_t x : words()) {
		for (int n = 0; n < 32; ++n) {
			bad += scale_shr_floor(Q<31>::from_raw(x), n).raw() != (x >> n) ? 1 : 0;
		}
	}
	return bad;
}

std::size_t shl_mismatches() {
	std::size_t bad = 0;
	for (const int32_t x : words()) {
		for (int n = 0; n < 32; ++n) {
			const auto wrapped = static_cast<int32_t>(static_cast<uint32_t>(x) << n);
			bad += scale_shl_wrap(Q<31>::from_raw(x), n).raw() != wrapped ? 1 : 0;
		}
	}
	return bad;
}

/// x clamped to 32 − @p n bits, then shifted left by @p n, wrapping; a zero shift returns x. The raw saturating shift
/// gives this for shifts 1 to 20; past 20 its clamp stops narrowing at 12 bits.
int32_t clamp_then_shift_reference(int32_t x, int n) {
	if (n == 0) {
		return x;
	}
	if (n <= 20) {
		return lshift_and_saturate_unknown(x, static_cast<uint8_t>(n));
	}
	const int64_t high = (int64_t{1} << (31 - n)) - 1;
	const int64_t clamped = x < -high - 1 ? -high - 1 : (x > high ? high : x);
	return static_cast<int32_t>(static_cast<uint32_t>(clamped) << n);
}

// Every shift below 32, the zero shift and the ones past 20 included.
std::size_t clamp_shift_mismatches() {
	std::size_t bad = 0;
	for (const int32_t x : words()) {
		for (int n = 0; n < 32; ++n) {
			bad += scale_shl_clamp_then_shift(Q<31>::from_raw(x), n).raw() != clamp_then_shift_reference(x, n) ? 1 : 0;
		}
	}
	return bad;
}

std::size_t pow2_mismatches() {
	std::size_t bad = 0;
	for (const int32_t x : words()) {
		for (int m = -31; m < 32; ++m) {
			const int32_t expected = m > 0 ? clamp_then_shift_reference(x, m) : increase_magnitude_and_saturate(x, m);
			bad += scale_pow2_sat(Q<31>::from_raw(x), m).raw() != expected ? 1 : 0;
		}
	}
	return bad;
}
} // namespace

// clang-format off
describe fixed_point_runtime_shift("the run-time shifts", ${
	it("floor-shift right by a run-time count as >> does", _ { expect(shr_mismatches()).to_equal(std::size_t{0}); });
	it("shift left by a run-time count, wrapping, as the unsigned << does", _ {
		expect(shl_mismatches()).to_equal(std::size_t{0});
	});
	it("clamp to 32 − n bits, then shift left; a zero shift leaves the value", _ {
		expect(clamp_shift_mismatches()).to_equal(std::size_t{0});
	});
	it("scale by a signed power of two: clamp then shift up, floor down", _ {
		expect(pow2_mismatches()).to_equal(std::size_t{0});
	});
});
// clang-format on

DELUGE_SPEC(fixed_point_runtime_shift_spec, fixed_point_runtime_shift)
