#include <cstdint>
#include <string>

#include "support/matchers/contract_matchers.h"
#include "support/spec_main.h"

import deluge.base.contract;

using deluge::test::matchers::calling;
using namespace deluge::contract;

namespace {

constexpr int checked_seven(bool reached = true) {
	check(1 + 1 == 2, "never"_f);
	expects(true);
	if (!reached) {
		fail("unreachable"_f);
	}
	return 7;
}

/// The site a call's violation names.
std::uintptr_t site_violated_by(void (*body)()) {
	try {
		const ExpectViolation scope;
		body();
	} catch (const Violation& violation) {
		return violation.site;
	}
	return 0;
}

void fail_e380() {
	check(false, "E380 voice {} gone"_f, 7);
}

void fail_e381() {
	check(false, "E381 voice {} gone"_f, 7);
}

} // namespace

// clang-format off
describe contract_checks("deluge::contract", ${
	it("returns from a holding check without a violation", _ {
		to_violate_contract(expect(calling([] { check(true, "E001 never"_f); })).not_());
	});

	it("violates with a failed check's rendered message", _ {
		to_violate_contract(expect(calling([] { check(false, "E380 voice {} gone"_f, 7); })), "E380 voice 7 gone");
	});

	it("fails expects and ensures with no message of their own", _ {
		to_violate_contract(expect(calling([] { expects(false); })), "precondition");
		to_violate_contract(expect(calling([] { ensures(false); })), "postcondition");
	});

	it("never returns from fail", _ {
		bool returned = false;
		to_violate_contract(expect(calling([&] {
			fail("unknown chain kind {}"_f, 3);
			returned = true;
		})), "unknown chain kind 3");
		expect(returned).to_equal(false);
	});

	it("checks audit only when audits are on", _ {
		if constexpr (kAudit) {
			to_violate_contract(expect(calling([] { audit(false); })), "audit");
			to_violate_contract(expect(calling([] { audit(false, "E9 too slow"_f); })), "E9 too slow");
		}
		else {
			to_violate_contract(expect(calling([] { audit(false); })).not_());
		}
	});

	it("names the violated site: the same site each time it fails, another check's apart", _ {
		const std::uintptr_t first = site_violated_by(&fail_e380);
		expect(first).not_().to_equal(std::uintptr_t{0});
		expect(site_violated_by(&fail_e380)).to_equal(first);
		expect(site_violated_by(&fail_e381)).not_().to_equal(first);
	});

	it("holds in a constant expression", _ {
		constexpr int kValue = checked_seven();
		expect(kValue).to_equal(7);
	});
});
// clang-format on

DELUGE_SPEC(contract_checks_spec, contract_checks)
