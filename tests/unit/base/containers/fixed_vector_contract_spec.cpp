// deluge.base.containers.fixed_vector's preconditions: reading past size() and popping an empty vector.
#include "support/matchers/contract_matchers.h"
#include "support/spec_main.h"

import std;
import deluge.base.containers.fixed_vector;

using deluge::base::containers::FixedVector;
using deluge::test::matchers::calling;

// clang-format off
describe fixed_vector_contract("deluge.base.containers.FixedVector's preconditions", $ {
	it("refuses an index at or past size()", _ {
		to_violate_contract(expect(calling([] {
			FixedVector<int, 4> v;
			(void)v.try_push_back(1);
			(void)v[1];
		})), "precondition");
	});

	it("refuses to pop an empty vector", _ {
		to_violate_contract(expect(calling([] {
			FixedVector<int, 4> v;
			v.pop_back();
		})), "precondition");
	});
});
// clang-format on

DELUGE_SPEC(fixed_vector_contract_spec, fixed_vector_contract)
