/// @file
/// @brief The automation view (`AutomationScene` through its root view) against the frozen frames (the legacy view's
/// or the scene's own, as each case's reference is), the first half of the written cases: each agrees.
///
/// One leg of the automation differential (`support/automation_ledger.h`), each half of the written cases run in a
/// process of its own, so each file stays well inside the scenes-spec timeout.

#include "support/automation_ledger.h"

#include "cppspec.hpp"

#include <vector>

#include "support/spec_main.h"

using namespace deluge::ui::test::automation_ledger;

// clang-format off
describe automation_differential_root_view("scenes/automation AutomationScene through its root view against the frozen frames, the written cases' first half", $ {
	it("agrees with the frozen frames on the written cases' first half, stopped and playing, through the scene's root view", _ {
		const std::vector<LedgerCase> cases = ledger_cases_half(0);
		const RootViewRuns runs = agrees_through_root_view(self, cases);
		expect(runs.ran).to_equal(2 * cases.size(), "every case, stopped and playing");
		expect(runs.root_view_cases).to_equal(2 * root_view_case_count(cases), "the root view's own cases");
	});
});
// clang-format on

DELUGE_SPEC(automation_differential_root_view_spec, automation_differential_root_view)
