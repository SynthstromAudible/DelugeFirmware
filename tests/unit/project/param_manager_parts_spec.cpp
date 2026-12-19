// A param manager as a record of parts: an undo puts back, member by member, what a step changed, and the undo budget
// counts its lanes' entries, never their nodes (the lane versions are shared and counted by the lanes' own records).
#include "project/param_automation.h"
#include "project/parts.h"

#include "support/printers/param_state_printer.h"

#include <cstddef>
#include <cstdint>
#include <optional>

#include "cppspec.hpp"
#include "support/spec_main.h"

using deluge::project::changed_bytes;
using deluge::project::DocAutoParam;
using deluge::project::DocCable;
using deluge::project::DocParamManager;
using deluge::project::DocParamSet;
using deluge::project::restore3;

namespace {

/// @brief A manager whose first engine block holds @p lanes lanes, the first with @p nodes nodes.
DocParamManager manager_with(std::size_t lanes, int32_t nodes) {
	DocParamManager manager;
	DocParamSet block;
	block.params.resize(lanes);
	for (int32_t pos = 0; pos < nodes; ++pos) {
		(void)block.params.front().write_nodes().insertSorted(pos, /*isDefinitelyLast=*/true);
	}
	manager.engine_params[0] = std::move(block);
	return manager;
}

} // namespace

// clang-format off
describe param_manager_parts_spec_body("a param manager's parts", ${
	it("puts back the cables a step added and keeps a newer expression change", _ {
		const DocParamManager before = manager_with(4, 0);
		DocParamManager after = before;
		after.cables.push_back(DocCable{.depth = {7}, .polarity = 0});
		DocParamManager current = after;
		current.expression = DocParamSet{};
		const auto undone = restore3(before, after, current);
		expect(undone.has_value()).to_be_true();
		expect(undone->cables).to_equal(before.cables);
		expect(undone->expression).to_equal(current.expression);
	});

	it("refuses where a member the step changed has changed since", _ {
		const DocParamManager before = manager_with(4, 0);
		DocParamManager after = before;
		after.cables.push_back(DocCable{.depth = {7}, .polarity = 0});
		DocParamManager current = after;
		current.cables.push_back(DocCable{.depth = {9}, .polarity = 1});
		expect(restore3(before, after, current).has_value()).to_be_false();
	});

	it("finds two lanes sharing a version equal", _ {
		const DocParamManager manager = manager_with(1, 1000);
		const DocParamManager copy = manager;
		expect(copy).to_equal(manager);
	});

	it("counts a changed manager's lane entries, not their nodes", _ {
		const DocParamManager bare = manager_with(8, 0);
		DocParamManager bare_after = bare;
		bare_after.cables.push_back(DocCable{.depth = {7}, .polarity = 0});
		const DocParamManager automated = manager_with(8, 1000);
		DocParamManager automated_after = automated;
		automated_after.cables.push_back(DocCable{.depth = {7}, .polarity = 0});
		const std::size_t bare_bytes = changed_bytes(bare, bare_after);
		expect(changed_bytes(automated, automated_after)).to_equal(bare_bytes);
		expect(bare_bytes).to_be_greater_than(8 * sizeof(DocAutoParam) - 1);
	});
});
// clang-format on

DELUGE_SPEC(param_manager_parts_spec, param_manager_parts_spec_body)
