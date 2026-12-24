// deluge.base.text.hex: fixed-width upper-case hexadecimal, as the song and pattern files hold note data, and its
// parse, which reads either case and refuses anything that is not a whole hexadecimal number.
#include <cppspec.hpp>

#include "support/matchers/value_matchers.h"
#include "support/spec_main.h"

import std;
import deluge.base.text.hex;

using deluge::test::matchers::hold_value;
namespace text = deluge::base::text;

namespace {
template <std::unsigned_integral U>
std::string hex_of(U value, int32_t digits = 2 * sizeof(U)) {
	std::array<char, 17> out{};
	return std::string{text::format_hex(out, value, digits)};
}

constexpr bool formats_at_compile_time() {
	std::array<char, 9> out{};
	return text::format_hex(out, 0xBEEFU, 4) == "BEEF" && out[4] == '\0';
}
} // namespace

static_assert(formats_at_compile_time());
static_assert(text::parse_hex<uint32_t>("7fFF") == 0x7FFFU);

// clang-format off
describe hex("deluge.base.text.hex", ${
	context("format_hex", _ {
		it("writes every nibble of the type by default, upper case, zero-padded", _ {
			expect(hex_of(uint32_t{0})).to_equal(std::string{"00000000"});
			expect(hex_of(uint32_t{0xDEADBEEF})).to_equal(std::string{"DEADBEEF"});
			expect(hex_of(uint8_t{0x0A})).to_equal(std::string{"0A"});
			expect(hex_of(uint16_t{0x1F})).to_equal(std::string{"001F"});
		});

		it("writes the low nibbles of a field narrower than the type", _ {
			expect(hex_of(uint32_t{0x7F}, 2)).to_equal(std::string{"7F"});
			expect(hex_of(uint32_t{0x1234}, 4)).to_equal(std::string{"1234"});
			expect(hex_of(uint32_t{0xABCDE}, 4)).to_equal(std::string{"BCDE"});
		});

		it("writes lower-case letters when asked", _ {
			std::array<char, 5> out{};
			expect(std::string{text::format_hex(out, uint16_t{0x1C75}, 4, text::HexCase::Lower)})
			    .to_equal(std::string{"1c75"});
			expect(std::string{text::format_hex(out, uint16_t{0xABCD}, 4, text::HexCase::Upper)})
			    .to_equal(std::string{"ABCD"});
		});

		it("terminates the text", _ {
			std::array<char, 4> out{'x', 'x', 'x', 'x'};
			(void)text::format_hex(out, uint8_t{0xFF});
			expect(out[2]).to_equal('\0');
		});
	});

	context("parse_hex", _ {
		it("reads either case", _ {
			expect(text::parse_hex<uint32_t>("DEADBEEF")).to(hold_value(0xDEADBEEFU));
			expect(text::parse_hex<uint32_t>("deadbeef")).to(hold_value(0xDEADBEEFU));
			expect(text::parse_hex<uint8_t>("0a")).to(hold_value(uint8_t{0x0A}));
		});

		it("refuses an empty field, a stray character, a prefix, a sign and a number too wide for the type", _ {
			expect(text::parse_hex<uint32_t>("")).not_().to_have_value();
			expect(text::parse_hex<uint32_t>("12G4")).not_().to_have_value();
			expect(text::parse_hex<uint32_t>("0x12")).not_().to_have_value();
			expect(text::parse_hex<uint32_t>("-1")).not_().to_have_value();
			expect(text::parse_hex<uint32_t>("100000000")).not_().to_have_value();
			expect(text::parse_hex<uint8_t>("100")).not_().to_have_value();
		});

		it("reads leading zeros past the type's width", _ {
			expect(text::parse_hex<uint32_t>("000000001")).to(hold_value(1U));
			expect(text::parse_hex<uint8_t>("000a")).to(hold_value(uint8_t{0x0A}));
			expect(text::parse_hex<uint16_t>("0FFFF")).to(hold_value(uint16_t{0xFFFF}));
			expect(text::parse_hex<uint16_t>("10000")).not_().to_have_value();
		});

		it("reads back what format_hex writes", _ {
			for (const uint32_t value : {0U, 1U, 0x80000000U, 0xFFFFFFFFU, 0x0BADF00DU}) {
				std::array<char, 9> out{};
				expect(text::parse_hex<uint32_t>(text::format_hex(out, value))).to(hold_value(value));
			}
		});
	});
});
// clang-format on

DELUGE_SPEC(hex_spec, hex)
