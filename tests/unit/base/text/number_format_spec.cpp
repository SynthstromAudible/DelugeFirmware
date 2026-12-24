// deluge.base.text.number_format: integers, fixed-point decimals and slot names as text, NUL-terminated, on
// std::to_chars. The ubsan tree runs it too, where a signed overflow in the formatting fails the spec.
#include <cppspec.hpp>

#include "support/spec_main.h"

import std;
import deluge.base.text.number_format;

namespace text = deluge::base::text;

namespace {
template <std::integral I>
std::string int_of(I value, int32_t min_digits = 1) {
	std::array<char, 24> out{};
	return std::string{text::format_int(out, value, min_digits)};
}

std::string fixed_of(float value, int32_t min_decimals, int32_t max_decimals) {
	std::array<char, 64> out{};
	return std::string{text::format_fixed(out, value, min_decimals, max_decimals)};
}

std::string slot_of(int32_t slot, int32_t sub_slot, int32_t min_digits = 1) {
	std::array<char, 16> out{};
	return std::string{text::format_slot(out, slot, sub_slot, min_digits)};
}

std::string decimal_of(int32_t value, int32_t places) {
	std::array<char, 24> out{};
	return std::string{text::format_decimal(out, value, places)};
}

constexpr bool formats_at_compile_time() {
	std::array<char, 12> out{};
	return text::format_int(out, -42, 3) == "-042" && out[4] == '\0';
}
static_assert(formats_at_compile_time());
} // namespace

// clang-format off
describe number_format("deluge.base.text.number_format", $ {
	it("writes zero, a negative number and padded ones; the sign is not padding", _ {
		expect(int_of(0)).to_equal(std::string{"0"});
		expect(int_of(-42)).to_equal(std::string{"-42"});
		expect(int_of(7, 3)).to_equal(std::string{"007"});
		expect(int_of(-7, 3)).to_equal(std::string{"-007"});
		expect(int_of(1234, 2)).to_equal(std::string{"1234"});
	});

	it("writes the extremes of every width (main #5429)", _ {
		expect(int_of(std::numeric_limits<int32_t>::max())).to_equal(std::string{"2147483647"});
		expect(int_of(std::numeric_limits<int32_t>::min())).to_equal(std::string{"-2147483648"});
		expect(int_of(std::numeric_limits<uint32_t>::max())).to_equal(std::string{"4294967295"});
		expect(int_of(std::numeric_limits<uint64_t>::max())).to_equal(std::string{"18446744073709551615"});
		expect(int_of(std::uint8_t{255})).to_equal(std::string{"255"});
	});

	it("writes what std::to_chars writes, at every power of ten and across the 32-bit range", _ {
		const auto oracle = []<typename I>(I value) {
			std::array<char, 24> out{};
			return std::string{out.data(), std::to_chars(out.data(), out.data() + out.size(), value).ptr};
		};
		uint64_t power = 1;
		for (int32_t exponent = 0; exponent < 20; ++exponent, power *= 10) {
			for (const uint64_t value : {power - 1, power, power + 1}) {
				expect(int_of(value)).to_equal(oracle(value));
				expect(int_of(static_cast<uint32_t>(value))).to_equal(oracle(static_cast<uint32_t>(value)));
			}
		}
		for (uint64_t value = 0; value <= std::numeric_limits<uint32_t>::max(); value += 999'983) {
			expect(int_of(static_cast<uint32_t>(value))).to_equal(oracle(static_cast<uint32_t>(value)));
			expect(int_of(-static_cast<int64_t>(value))).to_equal(oracle(-static_cast<int64_t>(value)));
		}
		expect(int_of(std::numeric_limits<int64_t>::min())).to_equal(std::string{"-9223372036854775808"});
	});

	it("terminates the text and fits it exactly into a buffer one longer", _ {
		std::array<char, 12> out{};
		out.fill('x');
		const std::string_view written = text::format_int(out, std::numeric_limits<int32_t>::min());
		expect(written.size()).to_equal(std::size_t{11});
		expect(out[11]).to_equal('\0');
	});

	it("rounds a float to its most decimals and trims zeros down to its fewest", _ {
		expect(fixed_of(3.0F, 0, 2)).to_equal(std::string{"3"});
		expect(fixed_of(3.0F, 1, 2)).to_equal(std::string{"3.0"});
		expect(fixed_of(2.25F, 0, 2)).to_equal(std::string{"2.25"});
		expect(fixed_of(2.25F, 0, 1)).to_equal(std::string{"2.2"});   // a half rounds to even
		expect(fixed_of(2.75F, 0, 1)).to_equal(std::string{"2.8"});
		expect(fixed_of(-1.5F, 0, 0)).to_equal(std::string{"-2"});
		expect(fixed_of(0.1F, 2, 2)).to_equal(std::string{"0.10"});
		expect(fixed_of(120.0F, 0, 0)).to_equal(std::string{"120"});
	});

	it("writes a value that rounds to zero without a sign", _ {
		expect(fixed_of(-0.001F, 0, 2)).to_equal(std::string{"0"});
		expect(fixed_of(-0.001F, 2, 2)).to_equal(std::string{"0.00"});
		expect(fixed_of(-0.0F, 0, 0)).to_equal(std::string{"0"});
		expect(fixed_of(-0.01F, 0, 2)).to_equal(std::string{"-0.01"});
	});

	it("writes infinity and not-a-number as to_chars does", _ {
		expect(fixed_of(std::numeric_limits<float>::infinity(), 0, 2)).to_equal(std::string{"inf"});
		expect(fixed_of(-std::numeric_limits<float>::infinity(), 0, 2)).to_equal(std::string{"-inf"});
		expect(fixed_of(std::numeric_limits<float>::quiet_NaN(), 0, 2)).to_equal(std::string{"nan"});
	});

	it("names a slot, with its sub-slot as a letter", _ {
		expect(slot_of(3, -1)).to_equal(std::string{"3"});
		expect(slot_of(3, 1)).to_equal(std::string{"3B"});
		expect(slot_of(7, 0, 3)).to_equal(std::string{"007A"});
		expect(slot_of(-4, 2, 2)).to_equal(std::string{"-04C"});
	});

	it("names the slot alone for a sub-slot no letter spells, as a hand-edited song can hold", _ {
		expect(slot_of(3, 26)).to_equal(std::string{"3"});
		expect(slot_of(3, -5)).to_equal(std::string{"3"});
	});

	it("pads nothing for a width of zero or less", _ {
		expect(int_of(5, 0)).to_equal(std::string{"5"});
		expect(int_of(-5, -3)).to_equal(std::string{"-5"});
		expect(int_of(0, 0)).to_equal(std::string{"0"});
	});

	it("gives a std::string for text that builds on it", _ {
		expect(text::int_text(-12)).to_equal(std::string{"-12"});
		expect(text::int_text(std::uint64_t{10'000'000'000})).to_equal(std::string{"10000000000"});
	});

	context("int_text", _ {
		it("pads to min_digits, the sign outside the padding", _ {
			expect(text::int_text(42)).to_equal(std::string{"42"});
			expect(text::int_text(42, 3)).to_equal(std::string{"042"});
			expect(text::int_text(0, 3)).to_equal(std::string{"000"});
			expect(text::int_text(-7, 3)).to_equal(std::string{"-007"});
			expect(text::int_text(12345, 3)).to_equal(std::string{"12345"});
			expect(text::int_text(INT32_MIN)).to_equal(std::string{"-2147483648"});
			expect(text::int_text(7, 20)).to_equal(std::string{"00000000000000000007"});
		});
	});

	context("format_decimal", _ {
		it("puts the point places digits from the right, with a whole digit always before it", _ {
			expect(decimal_of(1234, 2)).to_equal(std::string{"12.34"});
			expect(decimal_of(5, 2)).to_equal(std::string{"0.05"});
			expect(decimal_of(0, 2)).to_equal(std::string{"0.00"});
			expect(decimal_of(50, 3)).to_equal(std::string{"0.050"});
			expect(decimal_of(-5, 2)).to_equal(std::string{"-0.05"});
			expect(decimal_of(-5000, 2)).to_equal(std::string{"-50.00"});
			expect(decimal_of(INT32_MIN, 3)).to_equal(std::string{"-2147483.648"});
		});

		it("is format_int at no places", _ {
			expect(decimal_of(-12, 0)).to_equal(std::string{"-12"});
		});
	});
});
// clang-format on

DELUGE_SPEC(number_format_spec, number_format)
