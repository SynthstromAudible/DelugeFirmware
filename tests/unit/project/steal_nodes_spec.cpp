#include "project/param_automation.h"
#include "project/param_edit.h"
#include "project/param_layers.h"
#include "project/param_node.h"

#include <cstddef>
#include <cstdint>
#include <initializer_list>

#include <cppspec.hpp>

using namespace deluge::project;

namespace {
constexpr int32_t kLoop = 128;

DocAutoParam laneWithNodes(std::initializer_list<ParamNode> nodes) {
	DocAutoParam p;
	for (const ParamNode& node : nodes) {
		int32_t i = p.write_nodes().insertSorted(node.pos).value_or(-1);
		p.write_nodes()[i].set_interpolated(node.interpolated);
		set_node_value(0, p, p.write_nodes()[i], node.value);
	}
	return p;
}
} // namespace

// clang-format off
describe steal_nodes("stealNodes", ${
	it("steals the nodes after the wrap when the region's part before the wrap holds none", _ {
		// The region [100, 140) wraps to [0, 12): its only node is the one at 5, past the wrap.
		DocAutoParam p = laneWithNodes({ParamNode{.pos = 5, .value = 11, .interpolated = true}});
		StolenNodes stolen;
		stealNodes(LaneFrame{}, p, 100, 40, kLoop, &stolen);

		expect(stolen.size()).to_equal(std::size_t{1});
		expect(stolen[0].pos).to_equal(5 + kLoop - 100);
		expect(stolen[0].value).to_equal(11);
		expect(stolen[0].interpolated).to_be_true();
		expect(p.nodes().empty()).to_be_true();
	});

	it("steals the nodes on both sides of the wrap, in region order", _ {
		DocAutoParam p = laneWithNodes({ParamNode{.pos = 5, .value = 1}, ParamNode{.pos = 60, .value = 2},
		                                ParamNode{.pos = 110, .value = 3}});
		StolenNodes stolen;
		stealNodes(LaneFrame{}, p, 100, 40, kLoop, &stolen);

		expect(stolen.size()).to_equal(std::size_t{2});
		expect(stolen[0].pos).to_equal(10);
		expect(stolen[0].value).to_equal(3);
		expect(stolen[1].pos).to_equal(5 + kLoop - 100);
		expect(stolen[1].value).to_equal(1);
		expect(p.nodes().size()).to_equal(std::size_t{1});
		expect(p.nodes()[0].pos).to_equal(60);
	});
});

CPPSPEC_SPEC(steal_nodes)
