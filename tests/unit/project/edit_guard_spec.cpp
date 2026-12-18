#include "model_hooks_for_tests.h"
#include "project/edit_guard.h"

#include "cppspec.hpp"
#include "support/spec_main.h"

using namespace deluge::project;
using deluge::project::test::counts;

// clang-format off
describe edit_guard_spec_body("an edit guard", ${
	it("passes its kind to the hook", _ {
		const EditGuard guard{ModelEdit::LaneNodes};
		expect(counts.last_kind).to_equal(ModelEdit::LaneNodes);
	});

	it("counts nested guards whether or not they held", _ {
		const int32_t before = deluge_model_edit_depth();
		{
			const EditGuard outer{ModelEdit::NodeKernel};
			const EditGuard inner{ModelEdit::LaneNodes};
			expect(deluge_model_edit_depth()).to_equal(before + 2);
		}
		expect(deluge_model_edit_depth()).to_equal(before);
	});
});
// clang-format on

DELUGE_SPEC(edit_guard_spec, edit_guard_spec_body)
