/// @file
/// @brief The automation differential's seeded walks: the automation view against the frozen frames.
///
/// One leg of the automation differential (`support/automation_ledger.h`), run in its own process so each file stays
/// well inside the scenes-spec timeout.

#include <cstddef>
#include <string>

#include "support/automation_ledger.h"

#include "cppspec.hpp"
#include "support/spec_main.h"

using namespace deluge::ui::test::automation_ledger;

// clang-format off
describe automation_differential_walks("scenes/automation the seeded walks, the automation view against the frozen frames", $ {
	it("agrees with the frozen frames on every seeded walk, stopped and playing", _ {
		expect(agrees_through_root_view(self, walk_cases()).ran).to_be_greater_than(size_t{0});
	});
});
// clang-format on

DELUGE_SPEC(automation_differential_walks_spec, automation_differential_walks)
