/// @file
/// @brief The automation differential's seeded walks on every leg: into legacy, and the scene on its own shell and
/// through its root view, each against the frozen frames.
///
/// One leg of the automation differential (`support/automation_ledger.h`), run in its own process so each file stays
/// well inside the scenes-spec timeout.

#include "support/automation_ledger.h"

#include "cppspec.hpp"

#include <string>

#include "support/spec_main.h"

using namespace deluge::ui::test::automation_ledger;

// clang-format off
describe automation_differential_walks("scenes/automation the seeded walks, AutomationScene against the frozen frames", $ {
	it("plays every seeded walk into legacy, stopped and playing, each opening on the view in its context as its frozen "
	   "frames show", _ {
		plays_into_legacy(self, walk_cases());
	});

	it("agrees with the frozen frames on every seeded walk, stopped and playing, on the scene's own shell", _ {
		expect(agrees_on_scene_shell(self, walk_cases())).to_be_greater_than(size_t{0});
	});

	it("agrees with the frozen frames on every seeded walk, stopped and playing, through the scene's root view", _ {
		expect(agrees_through_root_view(self, walk_cases()).ran).to_be_greater_than(size_t{0});
	});
});
// clang-format on

DELUGE_SPEC(automation_differential_walks_spec, automation_differential_walks)
