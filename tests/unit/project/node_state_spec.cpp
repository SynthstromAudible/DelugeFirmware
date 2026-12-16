// A lane's node-state id: which state of its nodes it holds. Every write of the nodes gives the lane a fresh id, and an
// undo record that left the lane at one id refuses when it finds another, so a lane changed behind the history is a
// refused undo rather than a corrupt one.
#include "project/automation_codec.h"
#include "project/lane_records.h"
#include "project/node_state.h"
#include "project/param_automation.h"

#include "model_hooks_for_tests.h"

#include <cstddef>
#include <cstdint>
#include <new>
#include <string>
#include <tuple>
#include <utility>

#include "project/param_layers.h"

#include "cppspec.hpp"
#include "support/spec_main.h"

using deluge::project::DocAutoParam;
using deluge::project::encode_automation;
using deluge::project::kUnownedFrame;
using deluge::project::LaneNodes;
using deluge::project::LaneRecord;
using deluge::project::LaneVersion;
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
		const LaneVersion held = lane.version();
		(void)lane.write_nodes();
		lane.restore(held);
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

	it("copies a lane's version at a write while something else holds it, and leaves the held one as it was", _ {
		DocAutoParam lane;
		const LaneVersion held = lane.version();
		(void)lane.write_nodes().insertSorted(5);
		expect(held->nodes.size()).to_equal(std::size_t{0});
		expect(lane.nodes().size()).to_equal(std::size_t{1});
		expect(lane.version()).not_().to_equal(held);
	});

	it("writes a version nothing else holds in place", _ {
		DocAutoParam lane = lane_with_node_at(12);
		const LaneNodes* before = lane.version().get();
		(void)lane.write_nodes().insertSorted(30);
		expect(lane.version().get()).to_equal(before);
	});

	it("gives back a restored version's nodes and id", _ {
		DocAutoParam lane = lane_with_node_at(12);
		const LaneVersion held = lane.version();
		const NodeStateId id = lane.node_state();
		(void)lane.write_nodes().insertSorted(30);
		lane.restore(held);
		expect(lane.node_state()).to_equal(id);
		expect(lane.nodes().size()).to_equal(std::size_t{1});
		expect(lane.nodes()[0].pos).to_equal(12);
	});

	it("shares its version with a copy", _ {
		const DocAutoParam lane = lane_with_node_at(12);
		const DocAutoParam copy = lane;
		expect(copy.version()).to_equal(lane.version());
	});

	it("swaps a restored version in as one guarded edit", _ {
		using deluge::project::test::counts;
		DocAutoParam lane = lane_with_node_at(12);
		const LaneVersion held = lane.version();
		(void)lane.write_nodes().insertSorted(30);
		const int edits = counts.edits;
		const int unguarded = counts.unguarded_edits;
		lane.restore(held);
		expect(std::pair{counts.edits - edits, counts.unguarded_edits - unguarded}).to_equal(std::pair{1, 0});
	});

	it("swaps a held version's copy in as one guarded edit", _ {
		using deluge::project::test::counts;
		DocAutoParam lane = lane_with_node_at(12);
		const LaneVersion held = lane.version();
		const int edits = counts.edits;
		const int unguarded = counts.unguarded_edits;
		(void)lane.write_nodes();
		expect(std::pair{counts.edits - edits, counts.unguarded_edits - unguarded}).to_equal(std::pair{1, 0});
	});

	it("undoes and redoes a lane record as one compound edit, its nodes and clip offset together", _ {
		using deluge::project::test::counts;
		DocAutoParam lane = lane_with_node_at(12);
		LaneRecord record{.before = lane.version(), .after = {}, .clip_before = lane.clip_offset};
		(void)lane.write_nodes().insertSorted(30);
		lane.clip_offset += 7;
		record.after = lane.version();
		record.clip_after = lane.clip_offset;
		for (const bool undoing : {true, false}) {
			const int kernels = counts.kernels;
			const int lone = counts.lone_node_edits;
			const int unguarded = counts.unguarded_edits;
			if (undoing) {
				deluge::project::undo(lane, record);
			}
			else {
				deluge::project::redo(lane, record);
			}
			expect(std::tuple{counts.kernels - kernels, counts.lone_node_edits - lone, counts.unguarded_edits - unguarded})
			    .to_equal(std::tuple{1, 0, 0}, undoing ? "undo" : "redo");
		}
	});

	it("clears a held lane without copying its nodes, leaving the held version as it was", _ {
		using deluge::project::test::counts;
		DocAutoParam lane = lane_with_node_at(12);
		const LaneVersion held = lane.version();
		const int allocations = counts.allocations;
		lane.clear_nodes();
		expect(std::pair{lane.nodes().size(), counts.allocations - allocations}).to_equal(std::pair{std::size_t{0}, 0});
		expect(held->nodes.size()).to_equal(std::size_t{1});
		expect(lane.node_state()).not_().to_equal(held->id);
	});

	it("clears a lane nothing else holds in place, with a fresh id", _ {
		DocAutoParam lane = lane_with_node_at(12);
		const LaneNodes* before = lane.version().get();
		const NodeStateId id = lane.node_state();
		lane.clear_nodes();
		expect(lane.version().get()).to_equal(before);
		expect(lane.nodes().size()).to_equal(std::size_t{0});
		expect(lane.node_state()).not_().to_equal(id);
	});

	it("stays as it was when a write cannot copy its version", _ {
		DocAutoParam lane = lane_with_node_at(12);
		const LaneVersion held = lane.version();
		const NodeStateId id = lane.node_state();
		deluge::project::test::counts.fail_next_allocation = true;
		bool threw = false;
		try {
			(void)lane.write_nodes();
		} catch (const std::bad_alloc&) {
			threw = true;
		}
		deluge::project::test::counts.fail_next_allocation = false;
		expect(threw).to_be_true();
		expect(lane.version()).to_equal(held);
		expect(lane.node_state()).to_equal(id);
	});
});
// clang-format on

DELUGE_SPEC(node_state_spec, node_state_spec_body)
