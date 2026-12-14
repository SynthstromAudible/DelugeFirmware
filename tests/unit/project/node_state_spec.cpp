// A lane's node-state id: which state of its nodes it holds. Every write of the nodes gives the lane a fresh id, and an
// undo record that left the lane at one id refuses when it finds another, so a lane changed behind the history is a
// refused undo rather than a corrupt one.
#include "project/automation_codec.h"
#include "project/node_state.h"
#include "project/param_automation.h"

#include <cstdint>
#include <string>

#include "support/spec_main.h"

using deluge::project::DocAutoParam;
using deluge::project::encode_automation;
using deluge::project::kUnownedFrame;
using deluge::project::NodeStateId;

namespace {

/// A lane holding one step node at @p pos.
DocAutoParam lane_with_node_at(int32_t pos) {
	DocAutoParam lane;
	(void)lane.write_nodes().insertSorted(pos);
	return lane;
}

} // namespace

// clang-format off
describe node_state_spec_body("a lane's node-state id", ${
	it("gives the lane a fresh id at each write", _ {
		DocAutoParam lane;
		(void)lane.write_nodes();
		const NodeStateId first = lane.node_state();
		(void)lane.write_nodes();
		expect(first).not_().to_equal(NodeStateId{});
		expect(lane.node_state()).not_().to_equal(first);
	});

	it("keeps the id when the nodes are only read", _ {
		const DocAutoParam lane = lane_with_node_at(12);
		const NodeStateId before = lane.node_state();
		expect(lane.nodes().size()).to_equal(std::size_t{1});
		expect(lane.node_state()).to_equal(before);
	});

	it("carries the id into a copy", _ {
		const DocAutoParam lane = lane_with_node_at(12);
		const DocAutoParam copy = lane;
		expect(copy.node_state()).to_equal(lane.node_state());
	});

	it("takes back an id an undo restores", _ {
		DocAutoParam lane = lane_with_node_at(12);
		const NodeStateId before = lane.node_state();
		(void)lane.write_nodes();
		lane.restore_node_state(before);
		expect(lane.node_state()).to_equal(before);
	});

	it("keeps the id when a lane with no nodes takes a new base", _ {
		DocAutoParam lane;
		deluge::project::set_base(lane, 0, 1000);
		expect(lane.node_state()).to_equal(NodeStateId{});
	});

	it("keeps the id when a lane with no nodes changes reference", _ {
		DocAutoParam lane;
		lane.clip_offset = 500;
		deluge::project::set_absolute_nodes(lane, 0, true);
		expect(lane.node_state()).to_equal(NodeStateId{});
	});

	it("keeps the id when an empty lane takes an empty lane's values", _ {
		DocAutoParam lane;
		const DocAutoParam empty;
		deluge::project::assign_values(lane, 0, empty, 0);
		expect(lane.node_state()).to_equal(NodeStateId{});
	});

	it("saves the same text whatever the id", _ {
		const DocAutoParam a = lane_with_node_at(12);
		const DocAutoParam b = lane_with_node_at(12);
		expect(a.node_state()).not_().to_equal(b.node_state());
		expect(encode_automation(kUnownedFrame, a, true)).to_equal(encode_automation(kUnownedFrame, b, true));
	});
});
// clang-format on

DELUGE_SPEC(node_state_spec, node_state_spec_body)
