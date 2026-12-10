/// @file
/// @brief `AutomationScene` on its own shell against the frozen frames (legacy `AutomationView`'s or the scene's own,
/// as each case's reference is), every written ported case.
///
/// One leg of the automation differential (`support/automation_ledger.h`), run in its own process so each file stays
/// well inside the scenes-spec timeout.

#include "support/automation_ledger.h"

#include "cppspec.hpp"

#include <string>

#include "support/spec_main.h"

using namespace deluge::ui::test::automation_ledger;

// clang-format off
describe automation_differential_scene("scenes/automation AutomationScene on its own shell against the frozen frames", $ {
	it("agrees with the frozen frames on every written ported case, stopped and playing, on the scene's own shell", _ {
		expect(agrees_on_scene_shell(self, ledger_cases())).to_be_greater_than(size_t{0});
	});
});
// clang-format on

DELUGE_SPEC(automation_differential_scene_spec, automation_differential_scene)
