// A shared payload: copies share one immutable value, and the last holder to go hands it to the host's retire hook,
// which frees it once nothing can still be reading it.
#include "project/shared.h"

#include "model_hooks_for_tests.h"

#include "cppspec.hpp"
#include "support/spec_main.h"

using deluge::project::Shared;
using deluge::project::test::counts;

// clang-format off
describe shared_spec_body("a shared payload", ${
	it("shares one payload between copies", _ {
		const Shared<int> a = Shared<int>::make(7);
		const Shared<int> b = a;
		expect(b.get()).to_equal(a.get());
		expect(a.unique()).to_be_false();
		expect(*b).to_equal(7);
	});

	it("is unique again once a copy goes", _ {
		const Shared<int> a = Shared<int>::make(7);
		{
			const Shared<int> b = a;
		}
		expect(a.unique()).to_be_true();
	});

	it("retires the payload once, when the last holder goes", _ {
		const int before = counts.retires;
		{
			const Shared<int> a = Shared<int>::make(7);
			{
				const Shared<int> b = a;
				const Shared<int> c = b;
			}
			expect(counts.retires).to_equal(before);
		}
		expect(counts.retires).to_equal(before + 1);
	});

	it("hands the hook a link of its own: a held payload costs no allocation", _ {
		const int allocations = counts.allocations;
		const int frees = counts.frees;
		counts.hold_retires = true;
		{
			const Shared<int> a = Shared<int>::make(7);
		}
		counts.hold_retires = false;
		expect(counts.allocations).to_equal(allocations + 1);
		expect(counts.frees).to_equal(frees);
		deluge::project::test::free_held();
		expect(counts.frees).to_equal(frees + 1);
	});

	it("compares by identity", _ {
		const Shared<int> a = Shared<int>::make(7);
		const Shared<int> b = Shared<int>::make(7);
		const Shared<int> c = a;
		expect(a).not_().to_equal(b);
		expect(c).to_equal(a);
	});
});
// clang-format on

DELUGE_SPEC(shared_spec, shared_spec_body)
