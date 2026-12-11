/// @file
/// @brief The automation view (`AutomationScene` through its root view) against the frozen frames (the legacy view's
/// or the scene's own, as each case's reference is), every written case: the ported ones agree, the awaiting ones run
/// as known reds.
///
/// One leg of the automation differential (`support/automation_ledger.h`), run in its own process so each file stays
/// well inside the scenes-spec timeout.

#include "support/automation_ledger.h"

#include "cppspec.hpp"

#include <algorithm>
#include <string>

#include "support/spec_main.h"

using namespace deluge::ui::test::automation_ledger;

// clang-format off
describe automation_differential_root_view("scenes/automation AutomationScene through its root view against the frozen frames", $ {
	it("agrees with the frozen frames on every written ported case, stopped and playing, through the scene's root view", _ {
		const RootViewRuns runs = agrees_through_root_view(self, ledger_cases());
		expect(runs.ran).to_be_greater_than(size_t{0});
		expect(runs.root_view_cases).to_be_greater_than(size_t{0});
		const auto cases = ledger_cases();
		expect(runs.known_reds).to_equal(2 * static_cast<size_t>(std::ranges::count_if(cases, known_red)),
		                                 "every awaiting case runs as a known red, stopped and playing");
	});
});
// clang-format on

DELUGE_SPEC(automation_differential_root_view_spec, automation_differential_root_view)
