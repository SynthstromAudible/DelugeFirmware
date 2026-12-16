#include "model_hooks_for_tests.h"
#include "project/lane_play.h"
#include "project/lane_view.h"
#include "project/param_automation.h"
#include "project/param_edit.h"
#include "project/param_layers.h"

#include <cstdint>
#include <initializer_list>
#include <limits>
#include <optional>

#include <cppspec.hpp>

using deluge::project::base_value;
using deluge::project::DocAutoParam;
using deluge::project::kCableDepthRange;
using deluge::project::kFullRange;
using deluge::project::LaneFrame;
using deluge::project::LaneView;
using deluge::project::node_value;
using deluge::project::set_base;
using deluge::project::set_node_value;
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
	set_base(lane, 0, -7);
	for (const NodeSpec& n : nodes) {
		int32_t i = lane.write_nodes().insertSorted(n.pos).value_or(-1);
		set_node_value(0, lane, lane.write_nodes()[i], n.value);
		lane.write_nodes()[i].set_interpolated(n.interpolated);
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
		expect(play::seek(LaneView::of(lane, 0, kFullRange), state, at(30))).to_equal(true);
		expect(state.value).to_equal(1000);
		expect(state.interpolating()).to_equal(false);
	});

	it("seeks toward an interpolated node with the increment per half tick", _ {
		DocAutoParam lane = lane_of({{0, 1000, false}, {48, 2000, true}});
		play::PlayState state;
		(void)play::seek(LaneView::of(lane, 0, kFullRange), state, at(0));
		expect(state.value).to_equal(1000);
		expect(state.increment_per_half_tick()).to_equal(int64_t{((2000 >> 1) - (1000 >> 1)) / 48});
	});

	it("seeks reversed toward the node on the left", _ {
		DocAutoParam lane = lane_of({{0, 1000, true}, {48, 2000, true}});
		play::PlayState state;
		(void)play::seek(LaneView::of(lane, 0, kFullRange), state, at(30, true));
		expect(state.increment_per_half_tick()).to_equal(int64_t{((1000 >> 1) - (state.value >> 1)) / 30});
	});

	it("cancels an override when it seeks", _ {
		DocAutoParam lane = lane_of({{0, 1000, false}});
		play::PlayState state{.overriding = 12345};
		(void)play::seek(LaneView::of(lane, 0, kFullRange), state, at(10));
		expect(state.overriding).to_equal(0u);
	});

	it("does nothing to a lane with no nodes", _ {
		DocAutoParam lane;
		play::PlayState state{.value = 77, .overriding = 5};
		expect(play::seek(LaneView::of(lane, 0, kFullRange), state, at(10))).to_equal(false);
		expect(state.value).to_equal(77);
	});

	it("grabs the value at a position and nothing else", _ {
		DocAutoParam lane = lane_of({{0, 1000, false}, {48, 2000, false}});
		play::PlayState state{.overriding = 5};
		state.set_increment_per_half_tick(9);
		expect(play::grab(LaneView::of(lane, 0, kFullRange), state, 50, 96)).to_equal(true);
		expect(state.value).to_equal(2000);
		expect(state.increment_per_half_tick()).to_equal(int64_t{9});
		expect(state.overriding).to_equal(5u);
	});

	it("ticks an interpolation by ticks", _ {
		play::PlayState state{};
		state.set_increment_per_half_tick(100);
		expect(play::tick_ticks(state, 3)).to_equal(true);
		expect(state.value).to_equal(600);
	});

	it("ticks an interpolation by samples at the tick rate, the high word rounded as ARM's smmulr", _ {
		// 3 × 2^30 has a high word of 0 truncated and 1 rounded
		play::PlayState state{};
		state.set_increment_per_half_tick(3);
		(void)play::tick_samples(state, 7, 1 << 30);
		expect(state.value).to_equal(1 * 6 * 7);
	});

	it("holds a ramp past a limit there, keeping its unclamped value and its interpolation", _ {
		play::PlayState state{.value = std::numeric_limits<int32_t>::max() - 10};
		state.set_increment_per_half_tick(100);
		(void)play::tick_ticks(state, 1);
		expect(state.value).to_equal(std::numeric_limits<int32_t>::max());
		expect(state.wide()).to_equal(int64_t{std::numeric_limits<int32_t>::max()} + 190);
		expect(state.interpolating()).to_equal(true);
	});

	it("plays a ramp within its param's range, keeping its unclamped value", _ {
		play::PlayState state{};
		state.set((int64_t{1} << 30) - 10, kCableDepthRange);
		state.set_increment_per_half_tick(100);
		(void)play::tick_ticks(state, 1, kCableDepthRange);
		expect(state.value).to_equal(1 << 30);
		expect(state.wide()).to_equal((int64_t{1} << 30) + 190);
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
		play::Step step = play::step(LaneView::of(lane, 0, kFullRange), state, at(10), nullptr, true);
		expect(step.ticks_to_next).to_equal(38);
		expect(step.old_value.has_value()).to_equal(false);
	});

	it("jumps at a stepped node and returns the ticks to the next", _ {
		DocAutoParam lane = lane_of({{0, 1000, false}, {48, 2000, false}});
		play::PlayState state{.value = 1000};
		play::Step step = play::step(LaneView::of(lane, 0, kFullRange), state, at(48), nullptr, true);
		expect(state.value).to_equal(2000);
		expect(step.old_value.value_or(0)).to_equal(1000);
		expect(step.ticks_to_next).to_equal(48);
	});

	it("does not jump at an interpolated node unless every node must update", _ {
		DocAutoParam lane = lane_of({{0, 1000, false}, {48, 2000, true}});
		play::PlayState state{.value = 1000};
		expect(play::step(LaneView::of(lane, 0, kFullRange), state, at(48), nullptr, true).old_value.has_value()).to_equal(false);
		play::Context every = at(48);
		every.must_update_at_every_node = true;
		expect(play::step(LaneView::of(lane, 0, kFullRange), state, every, nullptr, true).old_value.value_or(0)).to_equal(1000);
		expect(state.value).to_equal(2000);
	});

	it("reversed, wraps to the node at the start and takes the value on its left", _ {
		DocAutoParam lane = lane_of({{0, 1000, false}, {48, 2000, false}});
		play::PlayState state{.value = 1000};
		play::Step step = play::step(LaneView::of(lane, 0, kFullRange), state, at(0, true), nullptr, true);
		expect(state.value).to_equal(2000);
		expect(step.ticks_to_next).to_equal(48);
	});

	it("holds an override inside its window", _ {
		DocAutoParam lane = lane_of({{0, 1000, false}, {48, 2000, false}});
		play::Context where = at(48);
		play::PlayState state{.value = 1500, .overriding = where.now - 100};
		play::Step step = play::step(LaneView::of(lane, 0, kFullRange), state, where, nullptr, true);
		expect(state.value).to_equal(1500);
		expect(state.overriding).to_equal(where.now - 100);
		expect(step.ticks_to_next).to_equal(48);
	});

	it("cancels an old override at a stepped node, then jumps", _ {
		DocAutoParam lane = lane_of({{0, 1000, false}, {48, 2000, false}});
		play::PlayState state{.value = 1500, .overriding = 5};
		(void)play::step(LaneView::of(lane, 0, kFullRange), state, at(48), nullptr, true);
		expect(state.overriding).to_equal(0u);
		expect(state.value).to_equal(2000);
	});

	it("limits the increment toward an interpolated node while an override eases out", _ {
		DocAutoParam lane = lane_of({{0, 1000, false}, {48, 1000000, true}});
		play::Context where = at(0);
		const uint32_t stamp = where.now - play::kSamplesToIgnoreAfterBeginOverride - 1;
		play::PlayState state{.value = 1000, .overriding = stamp};
		(void)play::step(LaneView::of(lane, 0, kFullRange), state, where, nullptr, true);
		expect(state.increment_per_half_tick()).to_equal(int64_t{1 << (26 - play::kOverrideDurationMagnitudeInterpolating)});
		expect(state.overriding).to_equal(stamp);
	});

	it("recording a latch, writes the reached node and inserts one where the clearing ends", _ {
		DocAutoParam copy = lane_of({{0, 1000, false}, {48, 2000, false}});
		play::Context where = at(48);
		where.recording = {.active = true, .ticks_to_clear = 10, .cut_pos = 1000};
		play::PlayState state{.value = 1500, .overriding = 1};
		play::Step step = play::step(LaneView::of(copy, 0, kFullRange), state, where, &copy, false);
		expect(copy.nodes().size()).to_equal(3);
		expect(node_value(0, copy, copy.nodes()[1])).to_equal(1500);
		expect(copy.nodes()[1].interpolated()).to_equal(true);
		expect(copy.nodes()[2].pos).to_equal(58);
		expect(node_value(0, copy, copy.nodes()[2])).to_equal(2000);
		expect(copy.nodes()[2].interpolated()).to_equal(true);
		expect(step.copy_written).to_equal(true);
		expect(step.ticks_to_next).to_equal(10);
		expect(state.overriding).to_equal(1u);
	});

	it("recording a latch before the cut, ends the clearing at the cut with a stepped node", _ {
		DocAutoParam copy = lane_of({{0, 1000, false}, {48, 2000, false}});
		play::Context where = at(48);
		where.recording = {.active = true, .ticks_to_clear = 10, .cut_pos = 55};
		play::PlayState state{.value = 1500, .overriding = 1};
		play::Step step = play::step(LaneView::of(copy, 0, kFullRange), state, where, &copy, false);
		expect(copy.nodes()[2].pos).to_equal(55);
		expect(copy.nodes()[2].interpolated()).to_equal(false);
		expect(step.ticks_to_next).to_equal(7);
	});

	it("recording a latch with no working copy, writes nothing and says so", _ {
		DocAutoParam lane = lane_of({{0, 1000, false}, {48, 2000, false}});
		play::Context where = at(48);
		where.recording = {.active = true, .ticks_to_clear = 10, .cut_pos = 1000};
		play::PlayState state{.value = 1500, .overriding = 1};
		play::Step step = play::step(LaneView::of(lane, 0, kFullRange), state, where, nullptr, true);
		expect(step.latched_without_copy).to_equal(true);
		expect(lane.nodes().size()).to_equal(2);
	});

	it("seeks reversed across the loop start toward the last node", _ {
		DocAutoParam lane = lane_of({{0, 1000, true}, {48, 2000, true}});
		play::PlayState state;
		(void)play::seek(LaneView::of(lane, 0, kFullRange), state, at(60, true));
		expect(state.increment_per_half_tick()).to_equal(int64_t{((2000 >> 1) - (state.value >> 1)) / 12});
	});

	it("seeks with float interpolation into the float increment only", _ {
		DocAutoParam lane = lane_of({{0, 1000, false}, {48, 2000, true}});
		play::PlayState state;
		play::Context where = at(0);
		where.float_interpolation = true;
		(void)play::seek(LaneView::of(lane, 0, kFullRange), state, where);
		expect(state.increment_per_half_tick()).to_equal(int64_t{0});
		expect(state.increment_float).to_equal(static_cast<float>((2000 >> 1) - (1000 >> 1)) / 48.0f);
	});

	it("ticks a float interpolation by samples at the tick rate", _ {
		// 2^30 is a quarter tick per sample: 4 samples are 6 half ticks
		play::PlayState state{.increment_float = 0.5f};
		(void)play::tick_samples(state, 4, 1 << 30);
		expect(state.value).to_equal(3);
	});

	it("ends a latch at a node when not recording, and leaves the value", _ {
		DocAutoParam lane = lane_of({{0, 1000, false}, {48, 2000, false}});
		play::Context where = at(48);
		play::PlayState state{.value = 1500, .overriding = 1};
		play::Step step = play::step(LaneView::of(lane, 0, kFullRange), state, where, nullptr, true);
		expect(state.overriding).to_equal(where.now - play::kSamplesToClearAfterRecord);
		expect(state.value).to_equal(1500);
		expect(step.old_value.has_value()).to_equal(false);
	});

	it("recording a latch whose next node is inside the clearing, ends the latch toward an interpolated node", _ {
		DocAutoParam copy = lane_of({{0, 1000, false}, {48, 2000, false}, {52, 2000, true}});
		play::Context where = at(48);
		where.recording = {.active = true, .ticks_to_clear = 10, .cut_pos = 1000};
		play::PlayState state{.value = 1500, .overriding = 1};
		(void)play::step(LaneView::of(copy, 0, kFullRange), state, where, &copy, false);
		expect(copy.nodes().size()).to_equal(3);
		expect(node_value(0, copy, copy.nodes()[1])).to_equal(1500);
		expect(state.overriding).to_equal(where.now - play::kSamplesToClearAfterRecord);
	});

	it("recording a latch whose next node is inside the clearing, cancels it toward a stepped node", _ {
		DocAutoParam copy = lane_of({{0, 1000, false}, {48, 2000, false}, {52, 2000, false}});
		play::Context where = at(48);
		where.recording = {.active = true, .ticks_to_clear = 10, .cut_pos = 1000};
		play::PlayState state{.value = 1500, .overriding = 1};
		(void)play::step(LaneView::of(copy, 0, kFullRange), state, where, &copy, false);
		expect(state.overriding).to_equal(0u);
	});

	it("recording, a pingpong leaves the reached node's value", _ {
		DocAutoParam copy = lane_of({{0, 1000, false}, {48, 2000, false}});
		play::Context where = at(48);
		where.pingponged = true;
		where.recording = {.active = true, .ticks_to_clear = 10, .cut_pos = 1000};
		play::PlayState state{.value = 1500, .overriding = 1};
		(void)play::step(LaneView::of(copy, 0, kFullRange), state, where, &copy, false);
		expect(node_value(0, copy, copy.nodes()[1])).to_equal(2000);
		expect(copy.nodes()[1].interpolated()).to_equal(true);
	});

	it("recording the song's lane into the arrangement, inserts one stepped node at the start", _ {
		DocAutoParam copy = lane_of({{48, 2000, false}, {90, 3000, false}});
		play::Context where = at(48);
		where.recording = {.active = true, .arranging_song = true, .ticks_to_clear = 10, .cut_pos = 1000};
		play::PlayState state{.value = 1500, .overriding = 1};
		play::Step step = play::step(LaneView::of(copy, 0, kFullRange), state, where, &copy, false);
		expect(copy.nodes().size()).to_equal(3);
		expect(copy.nodes()[0].pos).to_equal(0);
		expect(node_value(0, copy, copy.nodes()[0])).to_equal(3000);
		expect(copy.nodes()[0].interpolated()).to_equal(false);
		expect(step.ticks_to_next).to_equal(48);
	});

	it("recording the song's lane into the arrangement, inserts nothing when a node is at the start", _ {
		DocAutoParam copy = lane_of({{0, 500, false}, {48, 2000, false}, {90, 3000, false}});
		play::Context where = at(48);
		where.recording = {.active = true, .arranging_song = true, .ticks_to_clear = 10, .cut_pos = 1000};
		play::PlayState state{.value = 1500, .overriding = 1};
		play::Step step = play::step(LaneView::of(copy, 0, kFullRange), state, where, &copy, false);
		expect(copy.nodes().size()).to_equal(3);
		expect(node_value(0, copy, copy.nodes()[1])).to_equal(1500);
		expect(step.ticks_to_next).to_equal(42);
	});

	it("recording, deletes a node the write left on a straight run and finds the next node again", _ {
		DocAutoParam copy = lane_of({{0, 1000, true}, {24, 1500, true}, {48, 2000, false}});
		play::Context where = at(48);
		where.recording = {.active = true, .ticks_to_clear = 100, .cut_pos = 1000};
		play::PlayState state{.value = 2000, .overriding = 1};
		play::Step step = play::step(LaneView::of(copy, 0, kFullRange), state, where, &copy, false);
		expect(copy.nodes().size()).to_equal(2);
		expect(copy.nodes()[1].pos).to_equal(48);
		expect(step.ticks_to_next).to_equal(48);
	});

	it("recording reversed, inserts where the clearing ends to the left and keeps the reached node", _ {
		DocAutoParam copy = lane_of({{0, 1000, false}, {48, 2000, false}});
		const int32_t endsValue = deluge::project::getValueAtPos(LaneView::of(copy, 0, kFullRange), 38, 96, true);
		play::Context where = at(48, true);
		where.recording = {.active = true, .ticks_to_clear = 10, .cut_pos = 0};
		play::PlayState state{.value = 1500, .overriding = 1};
		play::Step step = play::step(LaneView::of(copy, 0, kFullRange), state, where, &copy, false);
		expect(copy.nodes().size()).to_equal(3);
		expect(copy.nodes()[1].pos).to_equal(38);
		expect(node_value(0, copy, copy.nodes()[1])).to_equal(endsValue);
		expect(copy.nodes()[1].interpolated()).to_equal(true);
		expect(node_value(0, copy, copy.nodes()[2])).to_equal(1500);
		expect(step.ticks_to_next).to_equal(10);
	});

	it("recording reversed, ends the clearing at the cut", _ {
		DocAutoParam copy = lane_of({{0, 1000, false}, {48, 2000, false}});
		play::Context where = at(48, true);
		where.recording = {.active = true, .ticks_to_clear = 10, .cut_pos = 45};
		play::PlayState state{.value = 1500, .overriding = 1};
		play::Step step = play::step(LaneView::of(copy, 0, kFullRange), state, where, &copy, false);
		expect(copy.nodes()[1].pos).to_equal(45);
		expect(step.ticks_to_next).to_equal(3);
	});

	it("plays a published lane without a trailing node at or past the length, and flags it", _ {
		DocAutoParam lane = lane_of({{0, 1000, false}, {48, 2000, false}, {96, 3000, false}});
		play::PlayState state{.value = 1000};
		play::Step step = play::step(LaneView::of(lane, 0, kFullRange), state, at(10), nullptr, true);
		expect(step.stray).to_equal(true);
		expect(step.ticks_to_next).to_equal(38);
	});
});

CPPSPEC_SPEC(lane_play)
