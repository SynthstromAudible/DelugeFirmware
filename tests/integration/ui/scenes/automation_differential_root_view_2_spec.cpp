/// @file
/// @brief The automation view (`AutomationScene` through its root view) against the frozen frames (the legacy view's
/// or the scene's own, as each case's reference is), the second half of the written cases: each agrees.
///
/// One leg of the automation differential (`support/automation_ledger.h`), each half of the written cases run in a
/// process of its own, so each file stays well inside the scenes-spec timeout.

#include <cstddef>
#include <vector>

#include "support/automation_ledger.h"

#include "cppspec.hpp"
#include "support/spec_main.h"

using namespace deluge::ui::test::automation_ledger;

// clang-format off
describe automation_differential_root_view_2("scenes/automation AutomationScene through its root view against the frozen frames, the written cases' second half", $ {
	it("agrees with the frozen frames on the written cases' second half, stopped and playing, through the scene's root view", _ {
		const std::vector<LedgerCase> cases = ledger_cases_half(1);
		const RootViewRuns runs = agrees_through_root_view(self, cases);
		expect(runs.ran).to_equal(2 * cases.size(), "every case, stopped and playing");
		expect(runs.root_view_cases).to_equal(2 * root_view_case_count(cases), "the root view's own cases");
		const std::vector<LedgerCase> written = ledger_cases();
		expect(ledger_cases_half(0).size() + cases.size()).to_equal(written.size(), "the two halves are every written case");
		expect(root_view_case_count(written)).to_be_greater_than(size_t{0});
	});
});
// clang-format on

DELUGE_SPEC(automation_differential_root_view_2_spec, automation_differential_root_view_2)
