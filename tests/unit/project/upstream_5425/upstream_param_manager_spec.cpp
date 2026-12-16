// #5425's tests/unit/parameters/param_manager_tests.cpp (upstream-pr/5425 at 9bdd98940), the tests whose subject the
// model owns, as legs over its lanes with upstream's values. A ParamManager's allocation and cloning is the engine's;
// a lane is a value the model copies.

#include "project/param_automation.h"
#include "project/param_edit.h"
#include "project/param_layers.h"

#include <cstdint>
#include <cstdlib>
#include <limits>

#include <cppspec.hpp>

using namespace deluge::project;

namespace {
/// upstream's setupValue() and addNode(): a lane whose clip value is @p value and whose one node is @p node.
DocAutoParam lane_with(int32_t value, int32_t node) {
	DocAutoParam lane;
	set_clip_value(lane, 0, value);
	(void)setNodeAtPos(LaneFrame{}, lane, 0, node, false);
	return lane;
}
} // namespace

// clang-format off
describe upstream_param_manager("#5425's ParamManager tests over the model's lanes", ${
	it("a copied lane keeps the part of its clip value a raised baseline hides", _ {
		constexpr int32_t kMax = std::numeric_limits<int32_t>::max();
		DocAutoParam source;
		set_clip_value(source, 0, kMax - 10);
		expect(base_value(100, source)).to_equal(kMax);
		const DocAutoParam destination = source;
		expect(base_value(0, source)).to_equal(kMax - 10);
		expect(base_value(0, destination)).to_equal(kMax - 10);
	});

	it("shifting an automated lane shifts its clip value too, which removing the nodes leaves", _ {
		DocAutoParam lane = lane_with(100, 300);
		shiftValues(lane, 50);
		expect(node_value(0, lane, lane.nodes()[0])).to_equal(int64_t{350});
		lane.write_nodes().clear();
		expect(base_value(0, lane)).to_equal(150);
	});

	it("converting automated aftertouch to channel pressure converts the clip value too", _ {
		DocAutoParam lane = lane_with(0, 1 << 29);
		transposeCCValuesToChannelPressure(LaneFrame{}, lane);
		expect(node_value(0, lane, lane.nodes()[0])).to_equal(int64_t{(1 << 28) + (1 << 30)});
		lane.write_nodes().clear();
		expect(base_value(0, lane)).to_equal(1 << 30);
	});
});
// clang-format on

CPPSPEC_SPEC(upstream_param_manager)
