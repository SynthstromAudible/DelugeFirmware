// #5425's tests/unit/parameters/track_link_tests.cpp (upstream-pr/5425 at 9bdd98940), the unlinked rows whose subject
// is a kernel over a lane's clip value: a region held past the range, region writes' ramps, trimming, pasting,
// nudging, and cutting or inserting arranger time. Upstream's values; a lane over a baseline of 0, as upstream's new
// synth and song volume start. README.md in this directory lists every upstream test and where it went.

#include "project/lane_view.h"
#include "project/param_automation.h"
#include "project/param_edit.h"
#include "project/param_layers.h"
#include "project/param_node.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <limits>
#include <string>
#include <utility>
#include <vector>

#include <cppspec.hpp>

using namespace deluge::project;

namespace {
constexpr int32_t kLoop = 32;
constexpr int32_t kInfinite = std::numeric_limits<int32_t>::max();
constexpr int32_t kStrength = 1 << 28;

/// A lane over a baseline of 0 with clip value 0, as upstream's fixtures start.
struct Lane {
	DocAutoParam lane;
	void node(int32_t pos, int32_t value, bool ramp) { (void)setNodeAtPos(LaneFrame{}, lane, pos, value, ramp); }
	void clip(int64_t value) { set_clip_value(lane, 0, value); }
	[[nodiscard]] int32_t at(int32_t pos, int32_t loop = kLoop) const {
		return getValueAtPos(LaneFrame{}, lane, static_cast<uint32_t>(pos), loop);
	}
	/// The automation editor's hold of the value at @p pos over [pos, pos + length), stopped.
	void hold(int32_t pos, int32_t length) {
		(void)hold_value_for_region(LaneFrame{}, lane, static_cast<uint32_t>(pos), static_cast<uint32_t>(length), kLoop,
		                            false, false, false, false, 0, false);
	}
	/// A region write stopped, ramping in and out as @p ramp says.
	void region(int32_t pos, int32_t length, int32_t value, bool ramp) {
		(void)setValueForRegion(LaneFrame{}, lane, static_cast<uint32_t>(pos), static_cast<uint32_t>(length), value,
		                        kLoop, ramp, ramp, false, false, 0, false);
	}
};

struct ArrangedNode {
	int32_t pos;
	int32_t value;
	bool ramp;
};

/// upstream's ArrangedSongVolume: the song's volume, whose loop is unbounded.
Lane arranged(const std::vector<ArrangedNode>& curve) {
	Lane song;
	for (const ArrangedNode& n : curve) {
		song.node(n.pos, n.value, n.ramp);
	}
	return song;
}
} // namespace

// clang-format off
describe upstream_layered_edits("#5425's unlinked Track Link rows over the model's kernels", ${
	it("PastingACurvePastTheRangeKeepsItsShape", _ {
		constexpr int32_t kHigh = std::numeric_limits<int32_t>::max() - (1 << 28);
		Lane source;
		Lane dest;
		source.node(0, 1 << 29, false);
		source.node(16, -(1 << 29), true);
		source.clip(kHigh);
		dest.clip(kHigh);
		CopiedAutomation clipboard;
		copyRegion(LaneFrame{}, source.lane, 0, 32, kLoop, false, clipboard);
		pasteRegion(LaneFrame{}, dest.lane, 0, 32, 1.0F, kLoop, false, clipboard);
		for (const int32_t pos : {0, 4, 8, 12}) {
			expect(dest.at(pos)).to_equal(source.at(pos));
		}
		expect(dest.at(4)).to_equal(std::numeric_limits<int32_t>::max());
	});

	it("HoldingARegionKeepsItsValuePastTheRange", _ {
		Lane volume;
		for (const int32_t pos : {0, 12, 24}) {
			volume.node(pos, 0x60000000, false);
		}
		volume.clip(0x40000000);
		volume.hold(9, 3);
		volume.hold(15, 3);
		volume.clip(0);
		for (const int32_t pos : {0, 9, 15, 24}) {
			expect(volume.at(pos)).to_equal(0x60000000);
		}
	});

	it("HoldingARegionKeepsTheLiveValuePastTheRange, the stored step's half", _ {
		// The live value's half is the players', which read the lane: no value of their own to hold
		Lane volume;
		for (const int32_t pos : {0, 12, 24}) {
			volume.node(pos, 0x60000000, false);
		}
		volume.clip(0x40000000);
		volume.hold(12, 3);
		volume.clip(0);
		expect(volume.at(12)).to_equal(0x60000000);
	});

	it("ARegionWriteRampsOnlyWhenAsked", _ {
		for (const bool asked : {false, true}) {
			Lane osc;
			osc.node(0, 0, false);
			osc.node(24, 0, false);
			osc.region(12, 3, 0x40000000, asked);
			const int32_t in = osc.at(6);
			const int32_t out = osc.at(13);
			expect(osc.at(12)).to_equal(0x40000000);
			expect(osc.at(20)).to_equal(0);
			if (asked) {
				expect(in).to_be_greater_than(0);
				expect(in).to_be_less_than(0x40000000);
				expect(out).to_be_greater_than(0);
				expect(out).to_be_less_than(0x40000000);
			}
			else {
				expect(std::pair{in, out}).to_equal(std::pair{0, 0x40000000});
			}
		}
	});

	it("OneWriteSetsARegionWhoseEndNodeMovesTheNodes", _ {
		// automation_region_tests.cpp: a region whose first pad holds a node and whose end does not takes one write,
		// however many nodes come before it (the storage-moved check is #5425's AutoParam mechanism, not ported)
		constexpr int32_t kStart = 48;
		constexpr int32_t kLength = 3;
		constexpr int32_t kWide = 96;
		std::vector<std::pair<int32_t, int32_t>> wrong;
		for (int32_t before = 0; before < kStart; ++before) {
			Lane pan;
			for (int32_t pos = 0; pos < before; ++pos) {
				pan.node(pos, 0, false);
			}
			pan.node(kStart, 0, false);
			(void)setValueForRegion(LaneFrame{}, pan.lane, kStart, kLength, kStrength, kWide, false, false, false, false,
			                        0, false);
			if (pan.at(kStart, kWide) != kStrength || pan.at(kStart + kLength - 1, kWide) != kStrength) {
				wrong.emplace_back(before, pan.at(kStart, kWide));
			}
		}
		expect(wrong).to_equal(std::vector<std::pair<int32_t, int32_t>>{});
	});

	it("TrimmingACurveToOneNodeKeepsItsValue, the trim's half", _ {
		// The undo's half is the step's lane snapshot (param_by_address's undo legs)
		Lane volume;
		volume.node(0, 1 << 29, false);
		volume.node(24, 1 << 27, false);
		const int32_t playing = volume.at(4);
		expect(playing).to_equal(1 << 29);
		trimToLength(LaneFrame{}, volume.lane, 16, kLoop, playing);
		expect(volume.lane.nodes().size()).to_equal(std::size_t{0});
		expect(clip_value(0, volume.lane)).to_equal(int64_t{1 << 29});
	});

	it("PastingOverEveryNodeKeepsTheCurrentValue", _ {
		Lane osc;
		osc.node(0, kStrength, false);
		osc.node(16, kStrength * 2, false);
		const int32_t before = osc.at(4);
		expect(before).to_equal(kStrength);
		CopiedAutomation clipboard;
		copyRegion(LaneFrame{}, osc.lane, 0, 32, kLoop, false, clipboard);
		pasteRegion(LaneFrame{}, osc.lane, 0, 32, 1.0F, kLoop, false, clipboard);
		expect(std::pair{osc.at(4), clip_value(0, osc.lane)}).to_equal(std::pair{before, int64_t{0}});
	});

	it("NudgingAStepOverTheLoopEndOntoTheOtherKeepsItsValue", _ {
		Lane lpf;
		lpf.node(0, 100, false);
		lpf.node(31, 200, false);
		expect(lpf.at(31)).to_equal(200);
		nudgeNonInterpolatingNodesAtPos(lpf.lane, 31, 1, kLoop);
		expect(lpf.at(0)).to_equal(200);
	});

	it("DeletingArrangerTimeKeepsTheStepBeforeTheCut", _ {
		Lane volume;
		volume.node(0, 100, false);
		volume.node(24, 200, false);
		expect(volume.at(4)).to_equal(100);
		deleteTime(volume.lane, 16, 16, kLoop);
		expect(volume.at(4, 16)).to_equal(100);
	});

	it("DeletingArrangerTimeOverEveryStepKeepsTheValueAfterTheCut", _ {
		Lane song = arranged({{0, 100, false}, {8, 200, false}});
		expect(song.at(20, 32)).to_equal(200);
		deleteTime(song.lane, 0, 16, kInfinite);
		expect(song.at(4, 16)).to_equal(200);
	});

	it("DeletingArrangerTimeThroughTheLastStepKeepsTheValueAfterTheCut", _ {
		for (const int32_t first : {0, 8}) {
			Lane song = arranged({{first, 100, false}, {24, 200, false}});
			expect(song.at(36, 96)).to_equal(200);
			expect(song.at(4, 96)).to_equal(first == 0 ? 100 : 200);
			deleteTime(song.lane, 16, 16, kInfinite);
			expect(song.lane.nodes().size()).to_equal(std::size_t{2});
			expect(std::array{song.at(4, 80), song.at(12, 80), song.at(16, 80), song.at(20, 80)})
			    .to_equal(std::array{first == 0 ? 100 : 200, 100, 200, 200});
		}
	});

	it("DeletingArrangerTimeKeepsARampRunningIntoTheCut", _ {
		struct Case {
			int32_t ramp_end;
			int32_t ramp_value;
			int32_t step_pos;
			int32_t step_value;
			std::size_t nodes_after;
		};
		for (const Case c : {Case{24, 2400, 0, 0, 3}, Case{24, 2400, 40, 3200, 4}, Case{48, 4800, 0, 0, 4}}) {
			Lane song = arranged({{0, 0, false}, {c.ramp_end, c.ramp_value, true}});
			if (c.step_pos != 0) {
				song.node(c.step_pos, c.step_value, false);
			}
			std::array<int32_t, 64> before{};
			for (int32_t pos = 0; pos < 64; ++pos) {
				before.at(static_cast<std::size_t>(pos)) = song.at(pos, kInfinite);
			}
			expect(before.at(8)).to_equal(800);
			deleteTime(song.lane, 16, 16, kInfinite);
			expect(song.lane.nodes().size()).to_equal(c.nodes_after);
			std::vector<int32_t> wrong;
			for (int32_t pos = 0; pos < 64; ++pos) {
				const int32_t played = pos < 16 ? before.at(static_cast<std::size_t>(pos))
				                                : (pos + 16 < 64 ? before.at(static_cast<std::size_t>(pos + 16)) : 0);
				if ((pos < 16 || pos + 16 < 64) && played != song.at(pos, kInfinite)) {
					wrong.push_back(pos);
				}
			}
			expect(wrong).to_equal(std::vector<int32_t>{});
		}
	});

	it("DeletingArrangerTimeKeepsBothPassagesAsTheyPlayed, with memory", _ {
		// Without memory: the harness cannot fail an allocation, and the kernel's nodes are a std::vector
		const std::vector<std::vector<ArrangedNode>> curves = {
		    {{0, 0, false}, {72, 7200, true}},
		    {{23, 0, false}, {72, 4900, true}},
		    {{0, 100, false}, {30, 200, false}, {48, 400, true}},
		    {{30, 100, true}, {36, 200, false}, {72, 500, false}},
		    {{0, 100, false}, {24, 200, false}},
		    {{8, 100, false}, {24, 200, false}},
		    {{0, 0, false}, {24, 2400, true}, {40, 3200, false}},
		    {{0, 1000, false}, {20, 0, true}, {30, 3000, true}, {50, 500, true}, {60, 600, false}},
		    {{10, 300, true}, {47, 900, true}, {48, 100, false}, {90, 2000, true}},
		    {{24, 700, false}, {47, 100, true}},
		    {{30, 100, false}},
		    {{5, 100, false}},
		    {{60, 100, true}, {72, 500, false}},
		    {{60, 100, true}, {72, 500, false}, {96, 501, false}, {120, 502, false}},
		    {{0, 0, false}, {30, 3000, true}, {72, 7200, true}, {96, 7200, false}, {120, 7200, false}},
		    {{30, 100, true}, {40, 900, true}, {50, 100, true}},
		    {{48, 100, true}, {60, 900, false}},
		    {{0, 100, false}, {72, 100, true}, {96, 500, false}},
		    {{8, 300, false}, {200, 900, true}},
		    {{30, 300, false}, {100, 900, true}, {140, 200, true}},
		};
		const std::vector<std::pair<int32_t, int32_t>> cuts = {{24, 24}, {16, 16}, {0, 16}, {1, 6},
		                                                       {23, 1},  {25, 23}, {160, 56}};
		constexpr int32_t kTicks = 240;
		constexpr int32_t kLate = 1000000;
		std::vector<std::string> wrong;
		for (std::size_t c = 0; c < curves.size(); ++c) {
			for (const auto [cut_start, cut_length] : cuts) {
				Lane song = arranged(curves[c]);
				std::array<int32_t, kTicks + 64> before{};
				for (int32_t tick = 0; tick < static_cast<int32_t>(before.size()); ++tick) {
					before.at(static_cast<std::size_t>(tick)) = song.at(tick, kInfinite);
				}
				const int32_t cut_end = cut_start + cut_length;
				const auto cut_nodes = std::ranges::count_if(
				    curves[c], [&](const ArrangedNode& n) { return n.pos >= cut_start && n.pos < cut_end; });
				const int32_t late = song.at(kLate + cut_length, kInfinite);
				const auto nodes_before = static_cast<std::ptrdiff_t>(song.lane.nodes().size());
				deleteTime(song.lane, cut_start, cut_length, kInfinite);
				const std::string what = "curve " + std::to_string(c) + ", cut " + std::to_string(cut_start) + "+"
				                         + std::to_string(cut_length);
				for (int32_t tick = 0; tick < kTicks; ++tick) {
					const int32_t played = before.at(static_cast<std::size_t>(tick < cut_start ? tick : tick + cut_length));
					if (std::abs(played - song.at(tick, kInfinite)) > 1) {
						wrong.push_back(what + ", tick " + std::to_string(tick));
					}
				}
				if (late != song.at(kLate, kInfinite)) {
					wrong.push_back(what + ", after the last node");
				}
				if (song.lane.nodes().empty()
				    || static_cast<std::ptrdiff_t>(song.lane.nodes().size()) > nodes_before - cut_nodes + 2) {
					wrong.push_back(what + ", nodes " + std::to_string(song.lane.nodes().size()));
				}
			}
		}
		expect(wrong).to_equal(std::vector<std::string>{});
	});

	it("DeletingArrangerTimeAddsNoNodeItDoesntNeed, with memory", _ {
		Lane ramped = arranged({{60, 100, true}, {72, 500, false}});
		deleteTime(ramped.lane, 24, 24, kInfinite);
		expect(ramped.lane.nodes().size()).to_equal(std::size_t{2});
		expect(std::array{ramped.at(12, kInfinite), ramped.at(36, kInfinite), ramped.at(48, kInfinite)})
		    .to_equal(std::array{100, 100, 500});

		Lane stepped = arranged({{0, 100, false}, {30, 200, false}, {48, 400, true}});
		deleteTime(stepped.lane, 24, 24, kInfinite);
		expect(stepped.lane.nodes().size()).to_equal(std::size_t{2});
		expect(std::array{stepped.at(23, kInfinite), stepped.at(24, kInfinite)}).to_equal(std::array{100, 400});

		Lane flat = arranged({{0, 100, false}, {72, 100, true}, {96, 500, false}});
		deleteTime(flat.lane, 24, 24, kInfinite);
		expect(flat.lane.nodes().size()).to_equal(std::size_t{3});
		expect(std::array{flat.at(40, kInfinite), flat.at(72, kInfinite)}).to_equal(std::array{100, 500});

		Lane two = arranged({{0, 100, false}, {60, 600, false}});
		deleteTime(two.lane, 24, 24, kInfinite);
		expect(two.lane.nodes().size()).to_equal(std::size_t{2});
		expect(std::array{two.at(35, kInfinite), two.at(36, kInfinite)}).to_equal(std::array{100, 600});
	});

	it("UndoingAnArrangerInsertRestoresTheFadeItStretched", _ {
		Lane song = arranged({{0, 0, false}, {72, 7200, true}});
		expect(song.at(12, kInfinite)).to_equal(1200);
		insertTime(song.lane, 24, 24);
		expect(song.at(12, kInfinite)).to_equal(900);
		remove_inserted_time(song.lane, 24, 24);
		expect(song.lane.nodes().size()).to_equal(std::size_t{2});
		std::vector<int32_t> wrong;
		for (int32_t tick = 0; tick <= 72; ++tick) {
			if (song.at(tick, kInfinite) != tick * 100) {
				wrong.push_back(tick);
			}
		}
		expect(wrong).to_equal(std::vector<int32_t>{});
	});
});
// clang-format on

CPPSPEC_SPEC(upstream_layered_edits)
