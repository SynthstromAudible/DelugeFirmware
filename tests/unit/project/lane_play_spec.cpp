#include "model_hooks_for_tests.h"
#include "project/lane_play.h"
#include "project/lane_view.h"

#include <cppspec.hpp>
#include <cstdint>
#include <limits>
#include <optional>

using deluge::project::DocAutoParam;
using deluge::project::LaneView;
namespace play = deluge::project::lane_play;

namespace {
/// A lane with a node at each of @p nodes (position, value, interpolated).
struct NodeSpec {
	int32_t pos;
	int32_t value;
	bool interpolated;
};
DocAutoParam lane_of(std::initializer_list<NodeSpec> nodes) {
	DocAutoParam lane;
	lane.current_value = -7;
	for (const NodeSpec& n : nodes) {
		int32_t i = lane.nodes.insertSorted(n.pos).value_or(-1);
		lane.nodes[i].value = n.value;
		lane.nodes[i].interpolated = n.interpolated;
	}
	return lane;
}
play::Context at(int32_t pos, bool reversed = false) {
	return {.pos = pos, .length = 96, .reversed = reversed, .now = 100000};
}
} // namespace

// clang-format off
describe lane_play("a lane's play state, seeked, ticked and stepped", ${
	it("seeks between stepped nodes to the left node's value, not interpolating", _ {
		DocAutoParam lane = lane_of({{0, 1000, false}, {48, 2000, false}});
		play::PlayState state;
		expect(play::seek(LaneView::of(lane), state, at(30))).to_equal(true);
		expect(state.value).to_equal(1000);
		expect(state.interpolating()).to_equal(false);
	});

	it("seeks toward an interpolated node with the increment per half tick", _ {
		DocAutoParam lane = lane_of({{0, 1000, false}, {48, 2000, true}});
		play::PlayState state;
		(void)play::seek(LaneView::of(lane), state, at(0));
		expect(state.value).to_equal(1000);
		expect(state.increment_per_half_tick).to_equal(((2000 >> 1) - (1000 >> 1)) / 48);
	});

	it("seeks reversed toward the node on the left", _ {
		DocAutoParam lane = lane_of({{0, 1000, true}, {48, 2000, true}});
		play::PlayState state;
		(void)play::seek(LaneView::of(lane), state, at(30, true));
		expect(state.increment_per_half_tick).to_equal(((1000 >> 1) - (state.value >> 1)) / 30);
	});

	it("cancels an override when it seeks", _ {
		DocAutoParam lane = lane_of({{0, 1000, false}});
		play::PlayState state{.overriding = 12345};
		(void)play::seek(LaneView::of(lane), state, at(10));
		expect(state.overriding).to_equal(0u);
	});

	it("does nothing to a lane with no nodes", _ {
		DocAutoParam lane;
		play::PlayState state{.value = 77, .overriding = 5};
		expect(play::seek(LaneView::of(lane), state, at(10))).to_equal(false);
		expect(state.value).to_equal(77);
	});

	it("grabs the value at a position and nothing else", _ {
		DocAutoParam lane = lane_of({{0, 1000, false}, {48, 2000, false}});
		play::PlayState state{.increment_per_half_tick = 9, .overriding = 5};
		expect(play::grab(LaneView::of(lane), state, 50, 96)).to_equal(true);
		expect(state.value).to_equal(2000);
		expect(state.increment_per_half_tick).to_equal(9);
		expect(state.overriding).to_equal(5u);
	});

	it("ticks an interpolation by ticks", _ {
		play::PlayState state{.increment_per_half_tick = 100};
		expect(play::tick_ticks(state, 3)).to_equal(true);
		expect(state.value).to_equal(600);
	});

	it("ticks an interpolation by samples at the tick rate, the high word rounded as ARM's smmulr", _ {
		// 3 × 2^30 has a high word of 0 truncated and 1 rounded
		play::PlayState state{.increment_per_half_tick = 3};
		(void)play::tick_samples(state, 7, 1 << 30);
		expect(state.value).to_equal(1 * 6 * 7);
	});

	it("saturates an increment that would overflow, and stops interpolating", _ {
		play::PlayState state{.value = std::numeric_limits<int32_t>::max() - 10, .increment_per_half_tick = 100};
		(void)play::tick_ticks(state, 1);
		expect(state.value).to_equal(std::numeric_limits<int32_t>::max());
		expect(state.interpolating()).to_equal(false);
	});

	it("carries a float interpolation's remainder across ticks", _ {
		play::PlayState state{.increment_float = 0.4f};
		(void)play::tick_ticks(state, 1);
		(void)play::tick_ticks(state, 1);
		(void)play::tick_ticks(state, 1);
		expect(state.value).to_equal(2);
		expect(static_cast<int32_t>((state.remainder_float * 100.0f) + 0.5f)).to_equal(40);
	});

	it("stamps an override with the time, never 0 or 1", _ {
		play::PlayState state;
		play::override_from(state, 1);
		expect(state.overriding).to_equal(0xFFFFFFFFu);
		play::override_from(state, 500);
		expect(state.overriding).to_equal(500u);
		play::latch(state);
		expect(state.overriding).to_equal(1u);
		play::cancel_override(state);
		expect(state.overriding).to_equal(0u);
	});

	it("waits until the next node, returning the ticks to it", _ {
		DocAutoParam lane = lane_of({{0, 1000, false}, {48, 2000, false}});
		play::PlayState state{.value = 1000};
		play::Step step = play::step(LaneView::of(lane), state, at(10), nullptr, true);
		expect(step.ticks_to_next).to_equal(38);
		expect(step.old_value.has_value()).to_equal(false);
	});

	it("jumps at a stepped node and returns the ticks to the next", _ {
		DocAutoParam lane = lane_of({{0, 1000, false}, {48, 2000, false}});
		play::PlayState state{.value = 1000};
		play::Step step = play::step(LaneView::of(lane), state, at(48), nullptr, true);
		expect(state.value).to_equal(2000);
		expect(step.old_value.value_or(0)).to_equal(1000);
		expect(step.ticks_to_next).to_equal(48);
	});

	it("does not jump at an interpolated node unless every node must update", _ {
		DocAutoParam lane = lane_of({{0, 1000, false}, {48, 2000, true}});
		play::PlayState state{.value = 1000};
		expect(play::step(LaneView::of(lane), state, at(48), nullptr, true).old_value.has_value()).to_equal(false);
		play::Context every = at(48);
		every.must_update_at_every_node = true;
		expect(play::step(LaneView::of(lane), state, every, nullptr, true).old_value.value_or(0)).to_equal(1000);
		expect(state.value).to_equal(2000);
	});

	it("reversed, wraps to the node at the start and takes the value on its left", _ {
		DocAutoParam lane = lane_of({{0, 1000, false}, {48, 2000, false}});
		play::PlayState state{.value = 1000};
		play::Step step = play::step(LaneView::of(lane), state, at(0, true), nullptr, true);
		expect(state.value).to_equal(2000);
		expect(step.ticks_to_next).to_equal(48);
	});

	it("holds an override inside its window", _ {
		DocAutoParam lane = lane_of({{0, 1000, false}, {48, 2000, false}});
		play::Context where = at(48);
		play::PlayState state{.value = 1500, .overriding = where.now - 100};
		play::Step step = play::step(LaneView::of(lane), state, where, nullptr, true);
		expect(state.value).to_equal(1500);
		expect(state.overriding).to_equal(where.now - 100);
		expect(step.ticks_to_next).to_equal(48);
	});

	it("cancels an old override at a stepped node, then jumps", _ {
		DocAutoParam lane = lane_of({{0, 1000, false}, {48, 2000, false}});
		play::PlayState state{.value = 1500, .overriding = 5};
		(void)play::step(LaneView::of(lane), state, at(48), nullptr, true);
		expect(state.overriding).to_equal(0u);
		expect(state.value).to_equal(2000);
	});

	it("limits the increment toward an interpolated node while an override eases out", _ {
		DocAutoParam lane = lane_of({{0, 1000, false}, {48, 1000000, true}});
		play::Context where = at(0);
		const uint32_t stamp = where.now - play::kSamplesToIgnoreAfterBeginOverride - 1;
		play::PlayState state{.value = 1000, .overriding = stamp};
		(void)play::step(LaneView::of(lane), state, where, nullptr, true);
		expect(state.increment_per_half_tick).to_equal(1 << (26 - play::kOverrideDurationMagnitudeInterpolating));
		expect(state.overriding).to_equal(stamp);
	});

	it("recording a latch, writes the reached node and inserts one where the clearing ends", _ {
		DocAutoParam copy = lane_of({{0, 1000, false}, {48, 2000, false}});
		play::Context where = at(48);
		where.recording = {.active = true, .ticks_to_clear = 10, .cut_pos = 1000};
		play::PlayState state{.value = 1500, .overriding = 1};
		play::Step step = play::step(LaneView::of(copy), state, where, &copy, false);
		expect(copy.nodes.size()).to_equal(3);
		expect(copy.nodes[1].value).to_equal(1500);
		expect(copy.nodes[1].interpolated).to_equal(true);
		expect(copy.nodes[2].pos).to_equal(58);
		expect(copy.nodes[2].value).to_equal(2000);
		expect(copy.nodes[2].interpolated).to_equal(true);
		expect(step.copy_written).to_equal(true);
		expect(step.ticks_to_next).to_equal(10);
		expect(state.overriding).to_equal(1u);
	});

	it("recording a latch before the cut, ends the clearing at the cut with a stepped node", _ {
		DocAutoParam copy = lane_of({{0, 1000, false}, {48, 2000, false}});
		play::Context where = at(48);
		where.recording = {.active = true, .ticks_to_clear = 10, .cut_pos = 55};
		play::PlayState state{.value = 1500, .overriding = 1};
		play::Step step = play::step(LaneView::of(copy), state, where, &copy, false);
		expect(copy.nodes[2].pos).to_equal(55);
		expect(copy.nodes[2].interpolated).to_equal(false);
		expect(step.ticks_to_next).to_equal(7);
	});

	it("recording a latch with no working copy, writes nothing and says so", _ {
		DocAutoParam lane = lane_of({{0, 1000, false}, {48, 2000, false}});
		play::Context where = at(48);
		where.recording = {.active = true, .ticks_to_clear = 10, .cut_pos = 1000};
		play::PlayState state{.value = 1500, .overriding = 1};
		play::Step step = play::step(LaneView::of(lane), state, where, nullptr, true);
		expect(step.latched_without_copy).to_equal(true);
		expect(lane.nodes.size()).to_equal(2);
	});

	it("plays a published lane without a trailing node at or past the length, and flags it", _ {
		DocAutoParam lane = lane_of({{0, 1000, false}, {48, 2000, false}, {96, 3000, false}});
		play::PlayState state{.value = 1000};
		play::Step step = play::step(LaneView::of(lane), state, at(10), nullptr, true);
		expect(step.stray).to_equal(true);
		expect(step.ticks_to_next).to_equal(38);
	});
});

CPPSPEC_SPEC(lane_play)
