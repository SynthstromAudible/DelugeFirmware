// deluge.base.text.hex's preconditions: a field of 1 to 2 * sizeof(U) digits, in a buffer with room for it and its
// terminator.
#include "support/matchers/contract_matchers.h"
#include "support/spec_main.h"

import std;
import deluge.base.text.hex;

using deluge::test::matchers::calling;
namespace text = deluge::base::text;

// clang-format off
describe hex_contract("deluge.base.text.hex's preconditions", $ {
	it("refuses a buffer without room for the terminator", _ {
		to_violate_contract(expect(calling([] {
			std::array<char, 2> out{};
			(void)text::format_hex(out, std::uint8_t{0xFF});
		})), "precondition");
	});

	it("refuses a field wider than the type", _ {
		to_violate_contract(expect(calling([] {
			std::array<char, 8> out{};
			(void)text::format_hex(out, std::uint8_t{0xFF}, 3);
		})), "precondition");
	});

	it("refuses a field of no digits", _ {
		to_violate_contract(expect(calling([] {
			std::array<char, 8> out{};
			(void)text::format_hex(out, std::uint32_t{1}, 0);
		})), "precondition");
	});
});
// clang-format on

DELUGE_SPEC(hex_contract_spec, hex_contract)
