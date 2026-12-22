// deluge.base.text.number_format's preconditions: room for the text and its terminator; decimals in range.
#include "support/matchers/contract_matchers.h"
#include "support/spec_main.h"

import std;
import deluge.base.text.number_format;

using deluge::test::matchers::calling;
namespace text = deluge::base::text;

// clang-format off
describe number_format_contract("deluge.base.text.number_format's preconditions", $ {
	it("refuses a buffer without room for the terminator", _ {
		to_violate_contract(expect(calling([] {
			std::array<char, 4> out{};
			(void)text::format_int(out, 1234);
		})), "precondition");
	});

	it("refuses fewer most-decimals than fewest", _ {
		to_violate_contract(expect(calling([] {
			std::array<char, 16> out{};
			(void)text::format_fixed(out, 1.0F, 3, 2);
		})), "precondition");
	});

	it("refuses a slot name without room for its letter", _ {
		to_violate_contract(expect(calling([] {
			std::array<char, 3> out{};
			(void)text::format_slot(out, 12, 0);
		})), "precondition");
	});
});
// clang-format on

DELUGE_SPEC(number_format_contract_spec, number_format_contract)
