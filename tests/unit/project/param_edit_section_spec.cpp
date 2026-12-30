#include "model_hooks_for_tests.h"
#include "project/backed_params.h"
#include "project/clip_params.h"
#include "project/param_address.h"
#include "project/param_automation.h"
#include "project/param_edit.h"
#include "project/param_layers.h"
#include "project/param_node.h"
#include "project/unrecorded.h"

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <cppspec.hpp>

using namespace deluge::project;
namespace test = deluge::project::test;

namespace {
constexpr int32_t kLoop = 96;

/// Four nodes over a 96-tick loop, the middle two interpolated.
DocAutoParam lane() {
	DocAutoParam p;
	set_base(p, 0, 7);
	int32_t value = 1 << 24;
	for (int32_t pos : {0, 24, 48, 72}) {
		int32_t i = p.write_nodes().insertSorted(pos).value_or(-1);
		set_node_value(0, p, p.write_nodes()[i], value);
		p.write_nodes()[i].set_interpolated(pos == 24 || pos == 48);
		value += 1 << 26;
	}
	return p;
}

/// Every node-editing kernel in param_edit.h, each run on a fresh lane, with a second lane to copy from.
std::vector<std::pair<std::string, std::function<void(DocAutoParam&, const DocAutoParam&)>>> kernels() {
	return {
	    {"setNodeAtPos",
		 [](DocAutoParam& p, const DocAutoParam& /*from*/) { (void)setNodeAtPos(LaneFrame{}, p, 30, 5, true); }},
	    {"insertTime", [](DocAutoParam& p, const DocAutoParam& /*from*/) { insertTime(p, 30, 12); }},
	    {"shiftHorizontally", [](DocAutoParam& p, const DocAutoParam& /*from*/) { shiftHorizontally(p, 10, kLoop); }},
	    {"shiftValues", [](DocAutoParam& p, const DocAutoParam& /*from*/) { shiftValues(p, 99); }},
	    {"generateRepeats",
		 [](DocAutoParam& p, const DocAutoParam& /*from*/) { generateRepeats(p, kLoop, kLoop * 2, false); }},
	    {"homogenizeRegion",
		 [](DocAutoParam& p, const DocAutoParam& /*from*/) {
		     (void)homogenizeRegion(LaneFrame{}, p, 20, 30, 5, false, false, kLoop, false, false);
	     }},
	    {"deleteTime", [](DocAutoParam& p, const DocAutoParam& /*from*/) { deleteTime(p, 20, 30, kLoop); }},
	    {"moveRegionHorizontally",
		 [](DocAutoParam& p, const DocAutoParam& /*from*/) { moveRegionHorizontally(p, 20, 10, 3, kLoop); }},
	    {"deleteNodesWithinRegion",
		 [](DocAutoParam& p, const DocAutoParam& /*from*/) { deleteNodesWithinRegion(LaneFrame{}, p, 20, 30, kLoop); }},
	    {"transposeCCValuesToChannelPressure",
		 [](DocAutoParam& p, const DocAutoParam& /*from*/) { transposeCCValuesToChannelPressure(LaneFrame{}, p); }},
	    {"flattenReverse", [](DocAutoParam& p, const DocAutoParam& /*from*/) { flattenReverse(p, kLoop); }},
	    {"trimToLength",
		 [](DocAutoParam& p, const DocAutoParam& /*from*/) { trimToLength(LaneFrame{}, p, 50, kLoop, 4321); }},
	    {"appendParam",
		 [](DocAutoParam& p, const DocAutoParam& source) { appendParam(LaneFrame{}, p, source, kLoop, 0, false); }},
	    {"nudgeNonInterpolatingNodesAtPos",
		 [](DocAutoParam& p, const DocAutoParam& /*from*/) { nudgeNonInterpolatingNodesAtPos(p, 72, 2, kLoop); }},
	    {"setValueForRegion",
		 [](DocAutoParam& p, const DocAutoParam& /*from*/) {
		     (void)setValueForRegion(LaneFrame{}, p, 20, 30, 5, kLoop, false, false, false, true, 10, false);
	     }},
	    {"pasteRegion",
		 [](DocAutoParam& p, const DocAutoParam& source) {
		     CopiedAutomation copied;
		     copyRegion(LaneFrame{}, source, 0, 48, kLoop, false, copied);
		     pasteRegion(LaneFrame{}, p, 48, 96, 1.0f, kLoop, false, copied);
	     }},
	    {"stealNodes",
		 [](DocAutoParam& p, const DocAutoParam& /*from*/) { stealNodes(LaneFrame{}, p, 20, 30, kLoop); }},
	    {"insertStolenNodes",
		 [](DocAutoParam& p, const DocAutoParam& /*from*/) {
		     StolenNodes stolen{ParamNode{.pos = 5, .value = 3, .interpolated = false}};
		     insertStolenNodes(LaneFrame{}, p, 20, 30, kLoop, stolen);
	     }},
	    {"makeInterpolationGoodAgain",
		 [](DocAutoParam& p, const DocAutoParam& /*from*/) {
		     (void)makeInterpolationGoodAgain(LaneFrame{}, p, kLoop, 4);
	     }},
	    {"recordLiveValue",
		 [](DocAutoParam& p, const DocAutoParam& /*from*/) {
		     (void)recordLiveValue(LaneFrame{}, p, 30, 5, 6, false, true, kLoop, false, false);
	     }},
	};
}
/// @brief A song lane over a @p length-tick arrangement: nodes at 0 and 24 inside it, and one at the arrangement's end,
///        as a region entered on its last step leaves it; each node's offset names it (1, 2, 3).
DocAutoParam lane_to_the_end(int32_t length) {
	DocAutoParam p;
	set_base(p, 0, 7);
	int64_t name = 1;
	for (const int32_t pos : {0, 24, length}) {
		const int32_t i = p.write_nodes().insertSorted(pos).value_or(-1);
		p.write_nodes()[i].set_offset(name++);
	}
	return p;
}

/// @brief @p p's nodes as "pos:offset", in order.
std::string nodes_of(const DocAutoParam& p) {
	std::string out;
	for (const auto& node : p.nodes()) {
		out += std::to_string(node.pos) + ":" + std::to_string(node.offset()) + " ";
	}
	return out;
}

} // namespace

// clang-format off
describe param_edit_section("the automation edit kernels, against the render", ${
	it("runs each kernel inside one guard, so every node op it makes is inside a compound edit", _ {
		for (auto& [name, kernel] : kernels()) {
			DocAutoParam p = lane();
			const DocAutoParam source = lane();
			test::counts = {};
			kernel(p, source);
			expect(test::counts.kernels).to_be_greater_than(0, name + " made no compound edit");
			expect(test::counts.lone_node_edits).to_equal(0, name + " made a node op outside its compound edit");
			expect(test::counts.unguarded_edits).to_equal(0, name);
			expect(test::counts.depth).to_equal(0, name);
		}
	});

	it("inserts a clip's store under a guard, and only when it is new", _ {
		ClipParams stores;
		test::counts = {};
		(void)stores.write(3, deluge::project::kUnrecorded);
		expect(test::counts.store_edits).to_equal(2, "the entry's insert, and its manager made");
		expect(test::counts.unguarded_edits).to_equal(0);
		test::counts = {};
		(void)stores.write(3, deluge::project::kUnrecorded);
		expect(test::counts.store_edits).to_equal(0);
		stores.remove(3, deluge::project::kUnrecorded);
		expect(test::counts.store_edits).to_equal(1);
		expect(test::counts.unguarded_edits).to_equal(0);
		expect(stores.find(3)).to_be_null();
	});

	it("inserts and drops an owner's stores under a guard", _ {
		BackedParams stores;
		const OwnerId drum = OwnerId::drum(4);
		test::counts = {};
		(void)stores.write(drum, std::nullopt, deluge::project::kUnrecorded);
		(void)stores.write(drum, 9, deluge::project::kUnrecorded);
		expect(test::counts.store_edits).to_equal(4, "each entry's insert, and its manager made");
		test::counts = {};
		(void)stores.write(drum, 9, deluge::project::kUnrecorded);
		expect(test::counts.store_edits).to_equal(0);
		stores.remove(drum, 9, deluge::project::kUnrecorded);
		stores.removeOwner(drum, deluge::project::kUnrecorded);
		expect(test::counts.store_edits).to_equal(2);
		expect(test::counts.unguarded_edits).to_equal(0);
		expect(stores.find(drum, std::nullopt)).to_be_null();
		expect(test::counts.depth).to_equal(0);
	});

	it("shifts a song lane round its arrangement and leaves a node at the end where it is (main #5459)", _ {
		DocAutoParam right = lane_to_the_end(kLoop);
		shiftHorizontally(right, 24, kLoop);
		expect(nodes_of(right)).to_equal(std::string{"24:1 48:2 96:3 "});
		DocAutoParam left = lane_to_the_end(kLoop);
		shiftHorizontally(left, -24, kLoop);
		expect(nodes_of(left)).to_equal(std::string{"0:2 72:1 96:3 "});
		DocAutoParam whole = lane_to_the_end(kLoop);
		shiftHorizontally(whole, kLoop + 24, kLoop);
		expect(nodes_of(whole)).to_equal(std::string{"24:1 48:2 96:3 "});
	});
});

CPPSPEC_SPEC(param_edit_section)
