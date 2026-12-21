// deluge.base.containers.fixed_vector: a vector whose capacity is in its type.
#include <cppspec.hpp>

#include "support/spec_main.h"

import std;
import deluge.base.containers.fixed_vector;

using deluge::base::containers::FixedVector;

namespace {
/// FixedVector is a literal type: a constant-evaluated fill and read.
constexpr int sum_of_three() {
	FixedVector<int, 4> v;
	(void)v.try_push_back(1);
	(void)v.try_push_back(2);
	(void)v.try_push_back(3);
	int sum = 0;
	for (const int x : v) {
		sum += x;
	}
	return sum;
}
static_assert(sum_of_three() == 6);
static_assert(FixedVector<int, 7>::capacity() == 7);

/// Equality reads the elements held, not the slots past size(). Checked at compile time: CppSpec can't print a
/// FixedVector for a to_equal failure.
constexpr bool equal_after_pop() {
	FixedVector<int, 3> a;
	FixedVector<int, 3> b;
	(void)a.try_push_back(1);
	(void)a.try_push_back(2);
	a.pop_back();
	(void)b.try_push_back(1);
	const bool same = a == b;
	(void)b.try_push_back(2);
	return same && a != b;
}
static_assert(equal_after_pop());
} // namespace

// clang-format off
describe fixed_vector("deluge.base.containers.FixedVector<T, N>", $ {
	it("appends until it holds N, then refuses and keeps what it holds", _ {
		FixedVector<int, 2> v;
		expect(v.try_push_back(1)).not_().to_be_null();
		expect(v.try_push_back(2)).not_().to_be_null();
		expect(v.try_push_back(3)).to_be_null();
		expect(v.size()).to_equal(std::size_t{2});
		expect(v[1]).to_equal(2);
	});

	it("returns the element it appended", _ {
		FixedVector<int, 2> v;
		int* added = v.try_push_back(5);
		*added = 6;
		expect(v[0]).to_equal(6);
	});

	it("pops, clears and iterates in order", _ {
		FixedVector<int, 3> v;
		(void)v.try_push_back(1);
		(void)v.try_push_back(2);
		(void)v.try_push_back(3);
		v.pop_back();
		expect(std::vector<int>(v.begin(), v.end())).to_equal(std::vector<int>{1, 2});
		v.clear();
		expect(v.empty()).to_be_true();
		expect(v.try_push_back(9)).not_().to_be_null();
	});
});
// clang-format on

DELUGE_SPEC(fixed_vector_spec, fixed_vector)
