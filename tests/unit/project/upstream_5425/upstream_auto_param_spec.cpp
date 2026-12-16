// #5425's tests/unit/parameters/auto_param_tests.cpp (upstream-pr/5425 at 9bdd98940), the tests whose subject the model
// owns, as legs over its lanes with upstream's values. README.md in this directory lists every upstream test and where
// it went.

#include "project/automation_codec.h"
#include "project/param_automation.h"
#include "project/param_edit.h"
#include "project/param_layers.h"
#include "project/param_node.h"

#include <cstdint>
#include <cstdlib>
#include <initializer_list>
#include <limits>

#include <cppspec.hpp>

using namespace deluge::project;

namespace {
constexpr int32_t kLoop = 32;
constexpr int32_t kInfinite = std::numeric_limits<int32_t>::max();

/// upstream's fixture: a clip value of 125 over a preset (baseline) of 100.
struct Fixture {
	int32_t preset = 100;
	DocAutoParam lane;
	Fixture() { set_clip_value(lane, preset, 125); }
	[[nodiscard]] LaneFrame frame() const { return LaneFrame{.baseline = preset}; }
	[[nodiscard]] int32_t at(uint32_t pos, int32_t loop = kLoop, bool reversed = false) const {
		return getValueAtPos(frame(), lane, pos, loop, reversed);
	}
	void node(int32_t pos, int32_t value, bool interpolated) {
		(void)setNodeAtPos(frame(), lane, pos, value, interpolated);
	}
	/// upstream's addCurve().
	void add_curve() {
		node(0, 135, false);
		node(16, 155, true);
	}
};
} // namespace

// clang-format off
describe upstream_auto_param("#5425's AutoParam tests over the model's lanes", ${
	it("a lane without nodes plays its clip value, following each change", _ {
		Fixture f;
		expect(f.at(0)).to_equal(125);
		set_clip_value(f.lane, f.preset, 145);
		expect(f.at(0)).to_equal(145);
	});

	it("nodes are stored as offsets from the clip value", _ {
		Fixture f;
		f.add_curve();
		expect(f.lane.nodes()[0].offset()).to_equal(int64_t{10});
		expect(f.lane.nodes()[1].offset()).to_equal(int64_t{30});
	});

	it("interpolating relative nodes gives the value between them, leaving the clip value", _ {
		Fixture f;
		f.add_curve();
		expect(f.at(8)).to_equal(145);
		expect(clip_value(f.preset, f.lane)).to_equal(int64_t{125});
	});

	it("changing the clip value moves the curve without rewriting a node", _ {
		Fixture f;
		f.add_curve();
		set_clip_value(f.lane, f.preset, 145);
		expect(f.at(8)).to_equal(165);
		expect(f.lane.nodes()[0].offset()).to_equal(int64_t{10});
		expect(f.lane.nodes()[1].offset()).to_equal(int64_t{30});
	});

	it("changing the baseline moves the clip value and curve without rewriting a node", _ {
		Fixture f;
		f.add_curve();
		f.preset = 110;
		expect(clip_value(f.preset, f.lane)).to_equal(int64_t{135});
		expect(f.at(8)).to_equal(155);
		expect(f.lane.nodes()[0].offset()).to_equal(int64_t{10});
	});

	it("setting the clip value back to the baseline keeps the curve", _ {
		Fixture f;
		f.add_curve();
		set_clip_value(f.lane, f.preset, f.preset);
		expect(f.at(8)).to_equal(120);
		expect(f.lane.nodes().size()).to_equal(std::size_t{2});
	});

	it("deleting the nodes returns the lane to its clip value", _ {
		Fixture f;
		f.add_curve();
		expect(f.at(8)).to_equal(145);
		f.lane.write_nodes().clear();
		expect(held(f.lane)).to_equal(true);
		expect(f.at(8)).to_equal(125);
	});

	it("reading absolute nodes and then the clip value rebuilds the offsets", _ {
		Fixture f;
		const DocAutoParam read = decode_automation("0x0000009100000087000000000000009B80000010", kLoop).value();
		assign_values(f.lane, f.preset, read, 0);
		set_base(f.lane, f.preset, 125);
		expect(clip_value(f.preset, f.lane)).to_equal(int64_t{125});
		expect(f.lane.nodes()[0].offset()).to_equal(int64_t{10});
		expect(f.lane.nodes()[1].offset()).to_equal(int64_t{30});
		expect(f.at(8)).to_equal(145);
	});

	it("reading a decimal value sets the clip value and removes the curve", _ {
		Fixture f;
		f.add_curve();
		assign_values(f.lane, f.preset, decode_automation("-12345", kLoop).value(), 0);
		expect(clip_value(f.preset, f.lane)).to_equal(int64_t{-12345});
		expect(f.lane.nodes().size()).to_equal(std::size_t{0});
	});

	it("a copied lane owns its curve and clip value", _ {
		Fixture original;
		original.add_curve();
		Fixture copy;
		copy.lane = original.lane;
		set_clip_value(copy.lane, copy.preset, 150);
		expect(copy.at(8)).to_equal(170);
		expect(original.at(8)).to_equal(145);
		copy.lane.write_nodes().clear();
		expect(copy.at(8)).to_equal(150);
		expect(original.lane.nodes().size()).to_equal(std::size_t{2});
	});

	it("a ramp from the last node to the first wraps across the loop end", _ {
		Fixture f;
		f.node(4, 135, true);
		f.node(20, 155, true);
		expect(f.at(0)).to_equal(140);
		expect(f.at(28)).to_equal(145);
		expect(f.at(4)).to_equal(135);
	});

	it("without a loop, the first and last nodes' values hold outside the curve", _ {
		Fixture f;
		f.node(4, 135, true);
		f.node(20, 155, true);
		expect(f.at(0, kInfinite)).to_equal(135);
		expect(f.at(28, kInfinite)).to_equal(155);
	});

	it("at a stepped node, forward play takes its value and reverse the one before", _ {
		Fixture f;
		f.node(0, 135, false);
		f.node(16, 155, false);
		expect(f.at(16, kLoop, false)).to_equal(155);
		expect(f.at(16, kLoop, true)).to_equal(135);
	});

	it("a lane whose nodes are deleted follows its baseline, and a new curve is relative again", _ {
		Fixture f;
		f.add_curve();
		f.lane.write_nodes().clear();
		f.preset = 110;
		expect(f.at(8)).to_equal(135);
		f.node(0, 155, false);
		expect(f.at(0)).to_equal(155);
		expect(f.lane.nodes()[0].offset()).to_equal(int64_t{20});
		f.lane.write_nodes().clear();
		expect(f.at(0)).to_equal(135);
	});

	it("a lane without nodes holds either extreme without allocating", _ {
		DocAutoParam standalone;
		set_base(standalone, kUnownedBaseline, std::numeric_limits<int32_t>::min());
		expect(base_value(kUnownedBaseline, standalone)).to_equal(std::numeric_limits<int32_t>::min());
		expect(standalone.nodes().capacity()).to_equal(std::size_t{0});
		set_base(standalone, kUnownedBaseline, std::numeric_limits<int32_t>::max());
		expect(base_value(kUnownedBaseline, standalone)).to_equal(std::numeric_limits<int32_t>::max());
		expect(standalone.nodes().capacity()).to_equal(std::size_t{0});
	});

	it("a lane moved off its baseline keeps its nodes' values", _ {
		Fixture f;
		f.add_curve();
		DocAutoParam standalone;
		assign_values(standalone, kUnownedBaseline, f.lane, f.preset);
		set_base(standalone, kUnownedBaseline, 0);
		expect(base_value(kUnownedBaseline, standalone)).to_equal(0);
		expect(getValueAtPos(LaneFrame{}, standalone, 0, kLoop)).to_equal(135);
		set_base(standalone, kUnownedBaseline, std::numeric_limits<int32_t>::min());
		expect(base_value(kUnownedBaseline, standalone)).to_equal(std::numeric_limits<int32_t>::min());
	});

	it("copying a lane keeps a clip value past the 32-bit range", _ {
		Fixture f;
		set_clip_value(f.lane, f.preset, int64_t{std::numeric_limits<int32_t>::max()} + 1000);
		DocAutoParam cloned;
		assign_values(cloned, 0, f.lane, f.preset);
		expect(clip_value(0, cloned)).to_equal(clip_value(f.preset, f.lane));
	});

	it("a node's packed offset holds every value in its 63 bits and saturates at the limits", _ {
		RelativeParamNode node;
		for (const int64_t value : {int64_t{0}, int64_t{-1},
		                            int64_t{std::numeric_limits<int32_t>::min()} - std::numeric_limits<int32_t>::max(),
		                            int64_t{std::numeric_limits<uint32_t>::max()} + 1, RelativeParamNode::kMinOffset,
		                            RelativeParamNode::kMaxOffset}) {
			node.set_offset(value);
			expect(node.offset()).to_equal(value);
		}
		node.set_offset(std::numeric_limits<int64_t>::max());
		expect(node.offset()).to_equal(RelativeParamNode::kMaxOffset);
		node.set_offset(std::numeric_limits<int64_t>::min());
		expect(node.offset()).to_equal(RelativeParamNode::kMinOffset);
		node.set_offset(RelativeParamNode::kMaxOffset - 1);
		node.set_offset(add_saturating(node.offset(), 5));
		expect(node.offset()).to_equal(RelativeParamNode::kMaxOffset);
	});
});
// clang-format on

CPPSPEC_SPEC(upstream_auto_param)
