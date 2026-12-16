#include "project/lane_view.h"
#include "project/param_automation.h"
#include "project/param_edit.h"
#include "project/param_layers.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <initializer_list>
#include <limits>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <cppspec.hpp>

using namespace deluge::project;

namespace {
constexpr int32_t kLoop = 96;
constexpr int32_t kClip = 1000;
constexpr int32_t kInt32Max = std::numeric_limits<int32_t>::max();

struct NodeSpec {
	int32_t pos;
	int64_t value;
	bool interpolated;
};

/// A lane over baseline 0 whose clip value is @p clip and whose nodes resolve to @p nodes' values. With @p absolute
/// its nodes hold their values outright, as every lane held them before the layers.
DocAutoParam lane_of(int64_t clip, std::initializer_list<NodeSpec> nodes, bool absolute) {
	DocAutoParam lane;
	lane.absolute_nodes = absolute;
	set_clip_value(lane, 0, clip);
	for (const NodeSpec& spec : nodes) {
		const int32_t i = lane.write_nodes().insertSorted(spec.pos).value_or(-1);
		lane.write_nodes()[i].set_interpolated(spec.interpolated);
		lane.write_nodes()[i].set_offset(spec.value - node_reference(0, lane));
	}
	return lane;
}

/// Four nodes over the loop, the middle two interpolated, values well clear of the clip value.
DocAutoParam curve(bool absolute) {
	return lane_of(kClip,
	               {{.pos = 0, .value = 1 << 24, .interpolated = false},
	                {.pos = 24, .value = 5 << 24, .interpolated = true},
	                {.pos = 48, .value = 9 << 24, .interpolated = true},
	                {.pos = 72, .value = 13 << 24, .interpolated = false}},
	               absolute);
}

/// A second curve with another clip value, for the kernels that move nodes between lanes.
DocAutoParam other_curve(bool absolute) {
	return lane_of(
	    3 * kClip,
	    {{.pos = 8, .value = 2 << 24, .interpolated = false}, {.pos = 40, .value = 6 << 24, .interpolated = true}},
	    absolute);
}

using Kernel = std::function<void(DocAutoParam&, const DocAutoParam&)>;

/// Every value-reading kernel, each run on a lane with a second lane (same representation) to take nodes from.
std::vector<std::pair<std::string, Kernel>> kernels() {
	const LaneFrame frame{};
	return {
	    {"setNodeAtPos", [=](DocAutoParam& p, const DocAutoParam&) { (void)setNodeAtPos(frame, p, 30, 5, true); }},
	    {"setValueForRegion",
	     [=](DocAutoParam& p, const DocAutoParam&) {
		     (void)setValueForRegion(frame, p, 20, 30, 77777, kLoop, true, false, false, true, 25, false);
	     }},
	    {"setValueForRegion over the whole loop",
	     [=](DocAutoParam& p, const DocAutoParam&) {
		     (void)setValueForRegion(frame, p, 0, kLoop, 77777, kLoop, false, false, false, false, 0, false);
	     }},
	    {"homogenizeRegion",
	     [=](DocAutoParam& p, const DocAutoParam&) {
		     (void)homogenizeRegion(frame, p, 20, 30, 4444, true, false, kLoop, false, false);
	     }},
	    {"recordLiveValue",
	     [=](DocAutoParam& p, const DocAutoParam&) {
		     (void)recordLiveValue(frame, p, 30, 5555, 6, false, true, kLoop, false, false);
	     }},
	    {"recordLiveValue, MPE",
	     [=](DocAutoParam& p, const DocAutoParam&) {
		     (void)recordLiveValue(frame, p, 30, 5555, 0, true, false, kLoop, false, false);
	     }},
	    {"shiftValues", [](DocAutoParam& p, const DocAutoParam&) { shiftValues(p, 99); }},
	    {"makeInterpolationGoodAgain",
	     [=](DocAutoParam& p, const DocAutoParam&) { (void)makeInterpolationGoodAgain(frame, p, kLoop, 25); }},
	    {"transposeCCValuesToChannelPressure",
	     [=](DocAutoParam& p, const DocAutoParam&) { transposeCCValuesToChannelPressure(frame, p); }},
	    {"copyRegion then pasteRegion",
	     [=](DocAutoParam& p, const DocAutoParam& source) {
		     CopiedAutomation copied;
		     copyRegion(frame, source, 0, 48, kLoop, false, copied);
		     pasteRegion(frame, p, 48, 96, 1.0F, kLoop, false, copied);
	     }},
	    {"appendParam",
	     [=](DocAutoParam& p, const DocAutoParam& source) { appendParam(frame, p, source, kLoop, 0, false); }},
	    {"appendParam, pingponging",
	     [=](DocAutoParam& p, const DocAutoParam& source) { appendParam(frame, p, source, kLoop, kLoop, true); }},
	    {"stealNodes then insertStolenNodes, across two clip values",
	     [=](DocAutoParam& p, const DocAutoParam& source) {
		     DocAutoParam from = source;
		     StolenNodes stolen;
		     stealNodes(frame, from, 0, 48, kLoop, &stolen);
		     insertStolenNodes(frame, p, 20, 40, kLoop, stolen);
	     }},
	    {"nudgeNonInterpolatingNodesAtPos",
	     [](DocAutoParam& p, const DocAutoParam&) { nudgeNonInterpolatingNodesAtPos(p, 72, -1, kLoop); }},
	    {"deleteTime", [](DocAutoParam& p, const DocAutoParam&) { deleteTime(p, 10, 30, kLoop); }},
	    {"deleteTime of the last node", [](DocAutoParam& p, const DocAutoParam&) { deleteTime(p, 60, 30, kLoop); }},
	    {"insertTime", [](DocAutoParam& p, const DocAutoParam&) { insertTime(p, 30, 12); }},
	    {"trimToLength", [=](DocAutoParam& p, const DocAutoParam&) { trimToLength(frame, p, 50, kLoop, 4321); }},
	    {"generateRepeats, pingponging",
	     [](DocAutoParam& p, const DocAutoParam&) { generateRepeats(p, kLoop, kLoop * 3, true); }},
	    {"flattenReverse", [](DocAutoParam& p, const DocAutoParam&) { flattenReverse(p, kLoop); }},
	};
}

} // namespace

// clang-format off
describe param_edit_relative("the automation kernels over node offsets", ${
	it("resolves every kernel's result as the same kernel does on nodes that hold their values outright", _ {
		for (auto& [name, kernel] : kernels()) {
			DocAutoParam relative = curve(false);
			DocAutoParam absolute = curve(true);
			kernel(relative, other_curve(false));
			kernel(absolute, other_curve(true));
			// The same clip value, the same nodes, and the same value at every third position of three loops
			expect(clip_value(0, relative)).to_equal(clip_value(0, absolute), name + ": clip value");
			expect(relative.nodes().size()).to_equal(absolute.nodes().size(), name + ": node count");
			for (int32_t i = 0; i < static_cast<int32_t>(std::min(relative.nodes().size(), absolute.nodes().size())); i++) {
				const std::string at = name + ": node " + std::to_string(i);
				expect(relative.nodes()[i].pos).to_equal(absolute.nodes()[i].pos, at + " pos");
				expect(relative.nodes()[i].interpolated()).to_equal(absolute.nodes()[i].interpolated(), at + " interpolation");
				expect(node_value(0, relative, relative.nodes()[i]))
				    .to_equal(node_value(0, absolute, absolute.nodes()[i]), at + " value");
			}
			for (uint32_t pos = 0; pos < 3 * kLoop; pos += 3) {
				expect(getValueAtPos(LaneFrame{}, relative, pos, 3 * kLoop))
				    .to_equal(getValueAtPos(LaneFrame{}, absolute, pos, 3 * kLoop),
				              name + ": value at " + std::to_string(pos));
			}
		}
	});

	it("makes a held lane's interpolation good again as it does a lane of its own, leaving the holder alone", _ {
		DocAutoParam own = curve(false);
		DocAutoParam lane = curve(false);
		const DocAutoParam held = lane;
		const std::size_t before = held.nodes().size();
		expect(makeInterpolationGoodAgain(LaneFrame{}, own, kLoop, 25)).to_be_true();
		expect(makeInterpolationGoodAgain(LaneFrame{}, lane, kLoop, 25)).to_be_true();
		expect(lane.nodes().size()).to_equal(own.nodes().size());
		for (int32_t i = 0; i < static_cast<int32_t>(std::min(lane.nodes().size(), own.nodes().size())); i++) {
			expect(std::pair{lane.nodes()[i].pos, node_value(0, lane, lane.nodes()[i])})
			    .to_equal(std::pair{own.nodes()[i].pos, node_value(0, own, own.nodes()[i])}, "node " + std::to_string(i));
		}
		expect(held.nodes().size()).to_equal(before, "the holder keeps its nodes");
	});

	it("moves the whole curve when the clip value changes", _ {
		DocAutoParam lane = curve(false);
		std::vector<int64_t> offsets;
		std::vector<int64_t> values;
		for (const RelativeParamNode& node : lane.nodes()) {
			offsets.push_back(node.offset());
			values.push_back(node_value(0, lane, node));
		}
		set_clip_value(lane, 0, 2 * kClip);
		for (size_t i = 0; i < lane.nodes().size(); i++) {
			expect(lane.nodes()[static_cast<int32_t>(i)].offset()).to_equal(offsets[i]);
			expect(node_value(0, lane, lane.nodes()[static_cast<int32_t>(i)])).to_equal(values[i] + kClip);
		}
	});

	it("keeps the curve where it is when a base value is set", _ {
		DocAutoParam lane = curve(false);
		set_base(lane, 0, 2 * kClip);
		const DocAutoParam absolute = curve(true);
		for (int32_t i = 0; i < static_cast<int32_t>(lane.nodes().size()); i++) {
			expect(node_value(0, lane, lane.nodes()[i])).to_equal(node_value(0, absolute, absolute.nodes()[i]));
		}
		expect(clip_value(0, lane)).to_equal(int64_t{2 * kClip});
	});

	it("holds an overshooting ramp at the limit until its line comes back", _ {
		// Clip value 2^30 below the limit; a ramp of offsets 0 -> 2^31 -> 0 crosses the limit at 32 and comes back at 96.
		constexpr int64_t kClipValue = int64_t{kInt32Max} - (int64_t{1} << 30);
		DocAutoParam lane = lane_of(kClipValue,
		                            {{.pos = 0, .value = kClipValue, .interpolated = false},
		                             {.pos = 64, .value = kClipValue + (int64_t{1} << 31), .interpolated = true},
		                             {.pos = 128, .value = kClipValue, .interpolated = true}},
		                            false);
		constexpr int32_t kRampLoop = 192;
		expect(getValueAtPos(LaneFrame{}, lane, 16, kRampLoop)).to_equal(kInt32Max - (1 << 29));
		expect(getValueAtPos(LaneFrame{}, lane, 32, kRampLoop)).to_equal(kInt32Max);
		expect(getValueAtPos(LaneFrame{}, lane, 64, kRampLoop)).to_equal(kInt32Max);
		expect(getValueAtPos(LaneFrame{}, lane, 96, kRampLoop)).to_equal(kInt32Max);
		expect(getValueAtPos(LaneFrame{}, lane, 112, kRampLoop)).to_equal(kInt32Max - (1 << 29));
		expect(lane.nodes()[1].offset()).to_equal(int64_t{1} << 31);
	});

	it("copies a cable lane's values whole, doubled into a param's, and pastes them back halved", _ {
		const LaneFrame cable{.baseline = 0, .range = kCableDepthRange};
		// The node resolves past the cable range: the clipboard holds it whole, doubled, rather than at the range's top
		DocAutoParam lane = lane_of((1 << 30) - 100,
		                            {{.pos = 0, .value = (int64_t{1} << 30) + 900, .interpolated = false}}, false);
		CopiedAutomation copied;
		copyRegion(cable, lane, 0, 48, kLoop, true, copied);
		expect(copied.nodes[0].value).to_equal((int64_t{1} << 31) + 1800);
		DocAutoParam into = lane_of(-5000, {}, false);
		pasteRegion(cable, into, 0, kLoop, 1.0F, kLoop, true, copied);
		expect(node_value(0, into, into.nodes()[0])).to_equal((int64_t{1} << 30) + 900);
		expect(getValueAtPos(cable, into, 0, kLoop)).to_equal(1 << 30);
	});

	// #5425's f751ab258 (AutoParam::paste): nothing of a region at or past the loop's end lands in it, for the render's
	// working copy as for the model
	it("pastes nothing for a region starting at or past the loop's end", _ {
		const LaneFrame frame{};
		const DocAutoParam source = other_curve(false);
		CopiedAutomation copied;
		copyRegion(frame, source, 0, 48, kLoop, false, copied);
		for (const int32_t start : {kLoop, kLoop + 24}) {
			DocAutoParam into = curve(false);
			const DocAutoParam before = into;
			pasteRegion(frame, into, start, start + 48, 1.0F, kLoop, false, copied);
			expect(into.nodes().size()).to_equal(before.nodes().size());
			for (int32_t i = 0; i < static_cast<int32_t>(into.nodes().size()); ++i) {
				expect(std::pair{into.nodes()[i].pos, into.nodes()[i].offset()})
				    .to_equal(std::pair{before.nodes()[i].pos, before.nodes()[i].offset()});
			}
		}
	});

	it("puts an overshooting ramp's stolen nodes back whole, its peak where it was", _ {
		const int64_t peak = int64_t{kInt32Max} + (int64_t{1} << 29);
		DocAutoParam lane = lane_of(0,
		                            {{.pos = 0, .value = 0, .interpolated = false},
		                             {.pos = 16, .value = peak, .interpolated = true},
		                             {.pos = 32, .value = 0, .interpolated = true}},
		                            false);
		StolenNodes stolen;
		stealNodes(LaneFrame{}, lane, 0, 48, kLoop, &stolen);
		expect(lane.nodes().size()).to_equal(std::size_t{0});
		insertStolenNodes(LaneFrame{}, lane, 0, 48, kLoop, stolen);
		expect(lane.nodes().size()).to_equal(std::size_t{3});
		if (lane.nodes().size() == 3) {
			expect(node_value(0, lane, lane.nodes()[1])).to_equal(peak);
		}
		expect(getValueAtPos(LaneFrame{}, lane, 18, kLoop)).to_equal(kInt32Max);
	});

	it("doubles a cable value within its range as it always did, the knob's end to 2^31 - 2", _ {
		expect(cable_to_param_value(1 << 30)).to_equal(int64_t{kInt32Max} - 1);
		expect(cable_to_param_value(-(1 << 30))).to_equal(-(int64_t{1} << 31));
		expect(cable_to_param_value(12345)).to_equal(int64_t{24690});
	});

	it("keeps every value when a lane's nodes become absolute, and back", _ {
		DocAutoParam lane = curve(false);
		const DocAutoParam absolute = curve(true);
		set_absolute_nodes(lane, 0, true);
		expect(lane.absolute_nodes).to_equal(true);
		for (int32_t i = 0; i < static_cast<int32_t>(lane.nodes().size()); i++) {
			expect(lane.nodes()[i].offset()).to_equal(absolute.nodes()[i].offset());
		}
		set_absolute_nodes(lane, 0, false);
		const DocAutoParam relative = curve(false);
		for (int32_t i = 0; i < static_cast<int32_t>(lane.nodes().size()); i++) {
			expect(lane.nodes()[i].offset()).to_equal(relative.nodes()[i].offset());
		}
	});

	it("keeps tempo's nodes absolute when its value changes", _ {
		DocAutoParam tempo = curve(true);
		std::vector<int64_t> values;
		for (const RelativeParamNode& node : tempo.nodes()) {
			values.push_back(node_value(0, tempo, node));
		}
		set_clip_value(tempo, 0, 7 * kClip);
		for (size_t i = 0; i < tempo.nodes().size(); i++) {
			expect(node_value(0, tempo, tempo.nodes()[static_cast<int32_t>(i)])).to_equal(values[i]);
		}
	});

	it("shortening past all but one node deletes the curve and keeps the playing value as the clip value", _ {
		DocAutoParam lane = curve(false);
		trimToLength(LaneFrame{}, lane, 20, kLoop, 5 << 24);
		expect(lane.nodes().size()).to_equal(std::size_t{0});
		expect(clip_value(0, lane)).to_equal(int64_t{5 << 24});
		DocAutoParam kept = curve(false);
		trimToLength(LaneFrame{}, kept, 50, kLoop, 5 << 24);
		expect(kept.nodes().size()).to_equal(std::size_t{3});
		expect(clip_value(0, kept)).to_equal(int64_t{kClip});
	});

	it("nudging a step onto the only other leaves one node with the nudged step's value", _ {
		DocAutoParam lane = lane_of(kClip,
		                            {{.pos = 0, .value = 1 << 24, .interpolated = false},
		                             {.pos = kLoop - 1, .value = 7 << 24, .interpolated = false}},
		                            false);
		nudgeNonInterpolatingNodesAtPos(lane, kLoop - 1, 1, kLoop);
		expect(lane.nodes().size()).to_equal(std::size_t{1});
		if (lane.nodes().size() == 1) {
			expect(lane.nodes()[0].pos).to_equal(0);
		}
		expect(getValueAtPos(LaneFrame{}, lane, 40, kLoop, false)).to_equal(7 << 24);
	});

	it("a whole-loop region write deletes the automation, then sets the clip value", _ {
		DocAutoParam lane = curve(false);
		const std::optional<RegionWriteResult> written =
		    setValueForRegion(LaneFrame{}, lane, 0, kLoop, 77777, kLoop, false, false, false, false, 0, false);
		expect(written.has_value()).to_be_true();
		if (written) {
			expect(written->automationChanged).to_be_true();
		}
		expect(lane.nodes().size()).to_equal(std::size_t{0});
		expect(clip_value(0, lane)).to_equal(int64_t{77777});
		DocAutoParam flat = lane_of(kClip, {}, false);
		const std::optional<RegionWriteResult> unchanged =
		    setValueForRegion(LaneFrame{}, flat, 0, kLoop, 77777, kLoop, false, false, false, false, 0, false);
		if (unchanged) {
			expect(unchanged->automationChanged).to_be_false();
		}
	});

	it("deleting arranger time keeps both passages as they played, within one of rounding where a node splits a ramp", _ {
		const std::vector<DocAutoParam> curves{
		    curve(false), other_curve(false),
		    lane_of(kClip, {{.pos = 10, .value = 1 << 24, .interpolated = false},
		                    {.pos = 50, .value = 9 << 24, .interpolated = true}}, false),
		    lane_of(kClip, {{.pos = 0, .value = 3 << 24, .interpolated = true},
		                    {.pos = 30, .value = 8 << 24, .interpolated = true},
		                    {.pos = 60, .value = 2 << 24, .interpolated = false}}, false),
		    lane_of(kClip, {{.pos = 20, .value = 4 << 24, .interpolated = true},
		                    {.pos = 40, .value = 4 << 24, .interpolated = true},
		                    {.pos = 70, .value = 1 << 24, .interpolated = true}}, false)};
		const std::vector<std::pair<int32_t, int32_t>> cuts{{5, 10}, {20, 10}, {30, 30}, {0, 20}, {60, 40}, {80, 20}, {45, 1}};
		std::vector<std::string> wrong;
		for (std::size_t c = 0; c < curves.size(); c++) {
			for (const auto [start, length] : cuts) {
				DocAutoParam after = curves[c];
				deleteTime(after, start, length, kInt32Max);
				for (int32_t t = 0; t < 200; t++) {
					const int64_t was = getValueAtPos(LaneFrame{}, curves[c], t < start ? t : t + length, kInt32Max, false);
					const int64_t is = getValueAtPos(LaneFrame{}, after, t, kInt32Max, false);
					if (is - was > 1 || was - is > 1) {
						wrong.push_back("curve " + std::to_string(c) + " cut " + std::to_string(start) + "+"
						                + std::to_string(length) + " tick " + std::to_string(t) + ": "
						                + std::to_string(is) + " not " + std::to_string(was));
					}
				}
			}
		}
		expect(wrong).to_equal(std::vector<std::string>{});
	});
});

CPPSPEC_SPEC(param_edit_relative)
