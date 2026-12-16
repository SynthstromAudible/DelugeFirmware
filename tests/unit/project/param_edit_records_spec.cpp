// The recording kernels: each lossy edit of a lane's nodes returns a record of what it dropped or rewrote, and undoing
// it gives back the lane node for node (pos, offset, interpolation), its clip offset and its node-state id; redoing it
// gives back the edited lane the same way, reading nothing but the record.
#include "project/lane_records.h"
#include "project/node_state.h"
#include "project/param_automation.h"
#include "project/param_edit.h"

#include "model_hooks_for_tests.h"
#include "project/param_layers.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <functional>
#include <initializer_list>
#include <new>
#include <optional>
#include <random>
#include <string>
#include <utility>
#include <vector>

#include <cppspec.hpp>

using namespace deluge::project;

namespace {
/// Plain allocations left before the next one fails; negative: none fails.
int g_allocations_left = -1;
} // namespace

// The record's own vectors allocate through these; the lane's nodes through the model's hooks, which never fail here
void* operator new(std::size_t bytes) {
	if (g_allocations_left == 0) {
		g_allocations_left = -1;
		throw std::bad_alloc{};
	}
	if (g_allocations_left > 0) {
		--g_allocations_left;
	}
	if (void* p = std::malloc(bytes == 0 ? 1 : bytes)) {
		return p;
	}
	throw std::bad_alloc{};
}
void operator delete(void* p) noexcept {
	std::free(p);
}
void operator delete(void* p, std::size_t /*bytes*/) noexcept {
	std::free(p);
}

namespace {

constexpr int32_t kLoop = 96;
constexpr LaneFrame kFrame{.baseline = 0};

struct NodeSpec {
	int32_t pos;
	int64_t offset;
	bool interpolated;
};

DocAutoParam lane_of(std::initializer_list<NodeSpec> nodes, int64_t clip = 1000) {
	DocAutoParam lane;
	lane.clip_offset = clip;
	for (const NodeSpec& spec : nodes) {
		const int32_t i = lane.write_nodes().insertSorted(spec.pos).value_or(-1);
		lane.write_nodes()[i].set_offset(spec.offset);
		lane.write_nodes()[i].set_interpolated(spec.interpolated);
	}
	return lane;
}

/// Everything undo and redo must give back: the nodes, the clip offset, the node-state id.
struct LaneState {
	std::vector<RelativeParamNode> nodes;
	int64_t clip_offset;
	NodeStateId state;
	bool operator==(const LaneState&) const = default;
};

LaneState state_of(const DocAutoParam& lane) {
	return {.nodes = {lane.nodes().begin(), lane.nodes().end()},
	        .clip_offset = lane.clip_offset,
	        .state = lane.node_state()};
}

std::string describe_lane(const LaneState& s) {
	std::string out = "clip=" + std::to_string(s.clip_offset) + " [";
	for (const RelativeParamNode& n : s.nodes) {
		out += std::to_string(n.pos) + ":" + std::to_string(n.offset()) + (n.interpolated() ? "i " : "s ");
	}
	return out + "]";
}

using Kernel = std::function<std::optional<LaneRecord>(DocAutoParam&)>;

/// Runs @p kernel on a copy of @p lane, then its undo and redo: what differs from the lane before and after, or "".
std::string round_trip(const DocAutoParam& lane, const Kernel& kernel) {
	DocAutoParam edited = lane;
	const LaneState before = state_of(edited);
	std::optional<LaneRecord> record = kernel(edited);
	const LaneState after = state_of(edited);
	if (!record) {
		return after == before
		           ? ""
		           : "no record, but the lane changed: " + describe_lane(before) + " -> " + describe_lane(after);
	}
	if (!undoable(edited, *record)) {
		return "undo refused";
	}
	undo(edited, *record);
	if (state_of(edited) != before) {
		return "undo: " + describe_lane(state_of(edited)) + " not " + describe_lane(before);
	}
	if (!redoable(edited, *record)) {
		return "redo refused";
	}
	redo(edited, *record);
	if (state_of(edited) != after) {
		return "redo: " + describe_lane(state_of(edited)) + " not " + describe_lane(after);
	}
	return "";
}

/// The lanes every kernel is run over: empty; one node; nodes at 0 and not; at and past the length; step and ramp.
std::vector<DocAutoParam> sample_lanes() {
	return {
	    lane_of({}),
	    lane_of({{.pos = 30, .offset = 5, .interpolated = false}}),
	    lane_of({{.pos = 0, .offset = 1, .interpolated = false},
	             {.pos = 24, .offset = 50, .interpolated = true},
	             {.pos = 48, .offset = -20, .interpolated = true},
	             {.pos = 72, .offset = 9, .interpolated = false}}),
	    lane_of({{.pos = 10, .offset = 7, .interpolated = true},
	             {.pos = 11, .offset = 8, .interpolated = false},
	             {.pos = 47, .offset = -3, .interpolated = false},
	             {.pos = 95, .offset = 4, .interpolated = true}}),
	    lane_of({{.pos = 20, .offset = 3, .interpolated = false},
	             {.pos = 96, .offset = 6, .interpolated = true},
	             {.pos = 120, .offset = -6, .interpolated = false}}),
	};
}

/// Each sample lane through @p kernel: the failures, by lane.
std::vector<std::string> over_samples(const Kernel& kernel) {
	std::vector<std::string> failures;
	int index = 0;
	for (const DocAutoParam& lane : sample_lanes()) {
		if (std::string failure = round_trip(lane, kernel); !failure.empty()) {
			failures.push_back("lane " + std::to_string(index) + ": " + failure);
		}
		++index;
	}
	return failures;
}

/// A generated lane: 0-24 nodes at distinct positions in [0, 384), random offsets and interpolation.
DocAutoParam generated_lane(std::mt19937& random) {
	std::uniform_int_distribution<int32_t> count{0, 24};
	std::uniform_int_distribution<int32_t> pos{0, 383};
	std::uniform_int_distribution<int64_t> offset{-(int64_t{1} << 31), int64_t{1} << 31};
	std::bernoulli_distribution ramp{0.5};
	DocAutoParam lane;
	lane.clip_offset = offset(random);
	const int32_t n = count(random);
	for (int32_t k = 0; k < n; ++k) {
		const int32_t at = pos(random);
		if (lane.nodes().firstAtOrAfter(at) < std::ssize(lane.nodes())
		    && lane.nodes()[lane.nodes().firstAtOrAfter(at)].pos == at) {
			continue;
		}
		const int32_t i = lane.write_nodes().insertSorted(at).value_or(-1);
		lane.write_nodes()[i].set_offset(offset(random));
		lane.write_nodes()[i].set_interpolated(ramp(random));
	}
	return lane;
}

} // namespace

// clang-format off
describe param_edit_records("the recording kernels and their exact inverses", ${
	context("shift", _ {
		it("undo restores the lane and redo the shifted one", _ {
			for (const int32_t amount : {1, -1, 7, -50, 96, 200}) {
				expect(over_samples([amount](DocAutoParam& lane) { return shift_recorded(lane, amount, kLoop); }))
				    .to_equal(std::vector<std::string>{});
			}
		});
	});

	context("insert time", _ {
		it("undo restores the lane and redo the lengthened one", _ {
			for (const int32_t pos : {0, 11, 48, 96}) {
				expect(over_samples([pos](DocAutoParam& lane) { return insert_time_recorded(lane, pos, 12); }))
				    .to_equal(std::vector<std::string>{});
			}
		});
	});

	context("delete time", _ {
		it("undo restores the lane and redo the cut one, a cut at the start, middle, end and over every node", _ {
			for (const auto [pos, length] : {std::pair{0, 12}, std::pair{20, 10}, std::pair{40, 40}, std::pair{84, 12},
			                                 std::pair{0, 96}, std::pair{11, 1}}) {
				expect(over_samples([pos, length](DocAutoParam& lane) {
					return delete_time_recorded(lane, pos, length, kLoop);
				})).to_equal(std::vector<std::string>{});
			}
		});
	});

	context("trim", _ {
		it("undo restores the lane and redo the trimmed one, a trim leaving fewer than two nodes among them", _ {
			for (const int32_t length : {96, 72, 48, 25, 12, 1}) {
				expect(over_samples([length](DocAutoParam& lane) {
					return trim_recorded(kFrame, lane, length, kLoop, 777);
				})).to_equal(std::vector<std::string>{});
			}
		});

		it("redo sets the base the trim set, whatever plays then", _ {
			DocAutoParam lane = lane_of({{.pos = 30, .offset = 5, .interpolated = false},
			                             {.pos = 60, .offset = 9, .interpolated = false}});
			std::optional<LaneRecord> record = trim_recorded(kFrame, lane, 40, kLoop, 777);
			expect(record.has_value()).to_equal(true);
			expect(lane.clip_offset).to_equal(int64_t{777});
			expect(undoable(lane, *record)).to_equal(true);
			undo(lane, *record);
			expect(redoable(lane, *record)).to_equal(true);
			redo(lane, *record);
			expect(lane.clip_offset).to_equal(int64_t{777});
		});
	});

	context("repeats", _ {
		it("undo restores the lane and redo the repeated one, pingpong and not", _ {
			for (const bool pingpong : {false, true}) {
				for (const auto [from, to] : {std::pair{96u, 192u}, std::pair{96u, 300u}, std::pair{48u, 96u},
				                              std::pair{96u, 48u}}) {
					expect(over_samples([=](DocAutoParam& lane) {
						return repeats_recorded(lane, from, to, pingpong);
					})).to_equal(std::vector<std::string>{});
				}
			}
		});
	});

	context("nudge", _ {
		it("undo restores the lane and redo the nudged one, onto a neighbour and across the loop edge", _ {
			for (const auto [pos, offset] : {std::pair{11, -1}, std::pair{10, 1}, std::pair{0, -1}, std::pair{95, 1},
			                                 std::pair{30, 1}, std::pair{72, 1}, std::pair{47, -1}}) {
				expect(over_samples([pos, offset](DocAutoParam& lane) {
					return nudge_recorded(lane, pos, offset, kLoop);
				})).to_equal(std::vector<std::string>{});
			}
		});
	});

	context("region move", _ {
		it("undo restores the lane and redo the moved one, over nodes already there", _ {
			for (const auto [pos, length] : {std::pair{10, 12}, std::pair{0, 24}, std::pair{84, 24}, std::pair{40, 96},
			                                 std::pair{46, 2}}) {
				for (const int32_t offset : {1, -1}) {
					expect(over_samples([=](DocAutoParam& lane) {
						return region_move_recorded(lane, pos, length, offset, kLoop);
					})).to_equal(std::vector<std::string>{});
				}
			}
		});
	});

	context("steal and insert stolen", _ {
		it("undo restores the lane and redo the stolen-from one", _ {
			for (const auto [pos, length] : {std::pair{10, 12}, std::pair{84, 24}, std::pair{0, 96}}) {
				expect(over_samples([=](DocAutoParam& lane) {
					StolenNodes stolen;
					return steal_recorded(kFrame, lane, pos, length, kLoop, &stolen);
				})).to_equal(std::vector<std::string>{});
			}
		});

		it("undo restores the destination and redo the nodes put into it, over a destination holding nodes", _ {
			const StolenNodes stolen{{.pos = 0, .value = 1100, .interpolated = false},
			                         {.pos = 5, .value = 900, .interpolated = true},
			                         {.pos = 30, .value = 1000, .interpolated = false}};
			for (const auto [pos, length] : {std::pair{8, 12}, std::pair{40, 40}, std::pair{90, 20}}) {
				expect(over_samples([=](DocAutoParam& lane) {
					return insert_stolen_recorded(kFrame, lane, pos, length, kLoop, stolen);
				})).to_equal(std::vector<std::string>{});
			}
		});
	});

	context("clear", _ {
		it("undo restores the nodes and the base, redo the base the clear set", _ {
			expect(over_samples([](DocAutoParam& lane) { return clear_recorded(lane, 4242); }))
			    .to_equal(std::vector<std::string>{});
		});
	});

	it("leaves the lane's id alone when it records nothing", _ {
		DocAutoParam lane = lane_of({{.pos = 30, .offset = 5, .interpolated = false}});
		const NodeStateId before = lane.node_state();
		const LaneVersion held = lane.version();
		expect(shift_recorded(lane, 0, kLoop).has_value()).to_equal(false);
		expect(trim_recorded(kFrame, lane, 96, kLoop, 0).has_value()).to_equal(false);
		expect(nudge_recorded(lane, 31, 1, kLoop).has_value()).to_equal(false);
		expect(lane.node_state()).to_equal(before);
		expect(lane.version()).to_equal(held);
	});

	it("copies nothing for a kernel that moves nothing", _ {
		using deluge::project::test::counts;
		DocAutoParam lane = lane_of({{.pos = 30, .offset = 5, .interpolated = false}});
		const int allocations = counts.allocations;
		expect(shift_recorded(lane, 0, kLoop).has_value()).to_equal(false);
		expect(insert_time_recorded(lane, 40, 12).has_value()).to_equal(false);
		expect(insert_time_recorded(lane, 0, 0).has_value()).to_equal(false);
		expect(counts.allocations - allocations).to_equal(0);
	});

	it("every record round-trips over generated lanes", _ {
		std::mt19937 random{0xC1};
		std::uniform_int_distribution<int32_t> pos{0, 383};
		std::uniform_int_distribution<int32_t> length{1, 383};
		std::uniform_int_distribution<int32_t> loop{2, 384};
		std::uniform_int_distribution<int> kernel{0, 9};
		std::bernoulli_distribution coin{0.5};
		std::vector<std::string> failures;
		for (int index = 0; index < 2000 && failures.size() < 5; ++index) {
			const DocAutoParam lane = generated_lane(random);
			const int32_t lane_length = loop(random);
			const int32_t at = pos(random) % lane_length;
			const int32_t span = 1 + length(random) % lane_length;
			const int32_t sign = coin(random) ? 1 : -1;
			const int choice = kernel(random);
			const Kernel run = [&](DocAutoParam& l) -> std::optional<LaneRecord> {
				switch (choice) {
				case 0: return shift_recorded(l, sign * span, lane_length);
				case 1: return insert_time_recorded(l, at, span);
				case 2: return delete_time_recorded(l, at, std::min(span, lane_length - at), lane_length);
				case 3: return trim_recorded(kFrame, l, span, lane_length, 31337);
				case 4: return repeats_recorded(l, static_cast<uint32_t>(lane_length), static_cast<uint32_t>(lane_length + span),
				                                sign > 0);
				case 5: return nudge_recorded(l, l.nodes().empty() ? at : l.nodes()[at % std::ssize(l.nodes())].pos, sign,
				                              std::max(lane_length, l.nodes().empty() ? 0 : l.nodes()[std::ssize(l.nodes()) - 1].pos + 1));
				case 6: return region_move_recorded(l, at, span, sign, lane_length);
				case 7: { StolenNodes stolen; return steal_recorded(kFrame, l, at, span, lane_length, &stolen); }
				case 8: return insert_stolen_recorded(kFrame, l, at, span, lane_length,
				                                      StolenNodes{{.pos = 0, .value = 1, .interpolated = true},
				                                                  {.pos = span / 2, .value = -4, .interpolated = false}});
				default: return clear_recorded(l, 99);
				}
			};
			if (std::string failure = round_trip(lane, run); !failure.empty()) {
				failures.push_back("seed index " + std::to_string(index) + " kernel " + std::to_string(choice) + ": "
				                   + failure + " from " + describe_lane(state_of(lane)));
			}
		}
		expect(failures).to_equal(std::vector<std::string>{});
	});

	it("undo after a preset save restores the values played", _ {
		DocAutoParam lane = lane_of({{.pos = 30, .offset = 5, .interpolated = false},
		                             {.pos = 60, .offset = 9, .interpolated = true}});
		const int32_t baseline_before = 0;
		const std::vector<int64_t> values_before{node_value(baseline_before, lane, lane.nodes()[0]),
		                                         node_value(baseline_before, lane, lane.nodes()[1])};
		std::optional<LaneRecord> record = trim_recorded(kFrame, lane, 40, kLoop, 777);
		expect(record.has_value()).to_equal(true);
		// The save moves the baseline down by 1000 and the lane's clip offset up by as much: the clip value stays
		const int32_t baseline_after = baseline_before - 1000;
		lane.clip_offset += 1000;
		keep_values(*record, 1000);
		expect(undoable(lane, *record)).to_equal(true);
		undo(lane, *record);
		expect(std::vector<int64_t>{node_value(baseline_after, lane, lane.nodes()[0]),
		                            node_value(baseline_after, lane, lane.nodes()[1])})
		    .to_equal(values_before);
	});

	it("leaves the lane as it was when its record runs out of room partway", _ {
		const std::vector<std::pair<std::string, std::function<void(DocAutoParam&)>>> kernels{
		    {"repeats", [](DocAutoParam& lane) { (void)repeats_recorded(lane, 48, 300, true); }},
		    {"shift", [](DocAutoParam& lane) { (void)shift_recorded(lane, 15, 60); }},
		    {"insert time", [](DocAutoParam& lane) { (void)insert_time_recorded(lane, 25, 12); }},
		    {"trim", [](DocAutoParam& lane) { (void)trim_recorded(kFrame, lane, 35, kLoop, 0); }},
		};
		std::vector<std::string> changed;
		for (const auto& [name, kernel] : kernels) {
			for (int failing = 0; failing < 64; ++failing) {
				DocAutoParam lane = lane_of({{.pos = 10, .offset = 1, .interpolated = false},
				                             {.pos = 20, .offset = 2, .interpolated = true},
				                             {.pos = 30, .offset = 3, .interpolated = false},
				                             {.pos = 40, .offset = 4, .interpolated = true}});
				const LaneState before = state_of(lane);
				const LaneVersion held = lane.version();
				bool threw = false;
				g_allocations_left = failing;
				try {
					kernel(lane);
				}
				catch (const std::bad_alloc&) {
					threw = true;
				}
				g_allocations_left = -1;
				if (!threw) {
					break;
				}
				if (state_of(lane) != before || lane.version() != held) {
					changed.push_back(name + " failing allocation " + std::to_string(failing) + ": "
					                  + describe_lane(state_of(lane)));
				}
			}
		}
		expect(changed).to_equal(std::vector<std::string>{});
	});
	it("counts the nodes of its version from before in its bytes", _ {
		DocAutoParam lane = lane_of({{.pos = 30, .offset = 5, .interpolated = false},
		                             {.pos = 60, .offset = 9, .interpolated = false}});
		std::optional<LaneRecord> record = clear_recorded(lane, 0);
		expect(record.has_value()).to_equal(true);
		expect(record_bytes(*record)).to_be_greater_than((2 * sizeof(RelativeParamNode)) - 1);
	});
	it("counts nothing for a record holding no version", _ {
		expect(record_bytes(LaneRecord{})).to_equal(std::size_t{0});
	});
	it("holds the lane's version from before, shared", _ {
		DocAutoParam lane = lane_of({{.pos = 10, .offset = 1, .interpolated = false},
		                             {.pos = 20, .offset = 2, .interpolated = false}});
		const LaneVersion before = lane.version();
		std::optional<LaneRecord> record = shift_recorded(lane, 15, 60);
		expect(record.has_value()).to_equal(true);
		if (record) {
			expect(record->before).to_equal(before);
			expect(record->after).to_equal(lane.version());
		}
	});
});
// clang-format on

CPPSPEC_SPEC(param_edit_records)
