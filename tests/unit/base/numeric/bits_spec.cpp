// deluge.base.numeric.bits: the bit and shift helpers the leaf libraries share.
#include "support/spec_main.h"
#include <cppspec.hpp>

import std.compat;

import deluge.base.numeric.bits;

using namespace deluge::base::numeric;

// clang-format off
describe bits("deluge.base.numeric.bits", ${
	it("names single bits and masks", _ {
		expect(bit_v<0>).to_equal(1);
		expect(bit_v<9>).to_equal(512);
		expect(bit_value_v<10>).to_equal(512);
		expect(bitmask_v<10>).to_equal(1023);
		expect((bit_v<31, uint32_t>)).to_equal(0x80000000u);
	});

	it("puts median_value one above the midpoint", _ {
		expect(median_value_v<uint32_t>).to_equal(0x80000000u);
		expect(median_value_v<int32_t>).to_equal(0);
	});

	it("rounds a right shift to nearest, halves up", _ {
		expect(rshift_round(5u, 1u)).to_equal(3u);
		expect(rshift_round(4u, 1u)).to_equal(2u);
		expect(rshift_round(0x400000u, 23u)).to_equal(1u);
		expect(rshift_round(0x3FFFFFu, 23u)).to_equal(0u);
	});

	it("shifts by a signed magnitude", _ {
		expect(increase_magnitude(96, 2)).to_equal(384);
		expect(increase_magnitude(96, 0)).to_equal(96);
		expect(increase_magnitude(96, -3)).to_equal(12);
		expect(increase_magnitude(-96, -3)).to_equal(-12);
	});

	it("rounds a shift near the top of the range without wrapping", _ {
		// value + half overflowed: 0xFFFFFFFF >> 1, rounded, is 0x80000000, not 0
		expect(rshift_round(0xFFFF'FFFFu, 1u)).to_equal(0x8000'0000u);
		expect(rshift_round(0xFFFF'FFFFu, 16u)).to_equal(0x1'0000u);
		expect(rshift_round(0xFFFF'7FFFu, 16u)).to_equal(0xFFFFu);
	});
});
// clang-format on

DELUGE_SPEC(bits_spec, bits)
