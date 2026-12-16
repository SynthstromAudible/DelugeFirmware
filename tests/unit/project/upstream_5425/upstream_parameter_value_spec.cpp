// #5425's tests/unit/parameter_value_tests.cpp (upstream-pr/5425 at 9bdd98940), the tests whose subject the model owns,
// as legs over its lanes with upstream's values. A ClipParamValue is a lane's clip value over its owner's baseline
// (clip_value, set_clip_value); binding it to another baseline is assign_values, which keeps the value. An
// AutoParamValue is a node's offset over a base: a one-node lane read with getValueAtPos.

#include "project/lane_play.h"
#include "project/lane_view.h"
#include "project/param_automation.h"
#include "project/param_edit.h"
#include "project/param_layers.h"

#include <cstdint>
#include <cstdlib>
#include <limits>

#include <cppspec.hpp>

using namespace deluge::project;

namespace {
constexpr int32_t kMin = std::numeric_limits<int32_t>::min();
constexpr int32_t kMax = std::numeric_limits<int32_t>::max();
constexpr int32_t kLoop = 32;

/// A clip value over @p baseline.
DocAutoParam clip_over(int32_t baseline, int64_t value) {
	DocAutoParam lane;
	set_clip_value(lane, baseline, value);
	return lane;
}

/// What @p lane plays over @p baseline, clamped.
int32_t played(int32_t baseline, const DocAutoParam& lane) {
	return base_value(baseline, lane);
}

/// @p lane moved to @p to from @p from, keeping its value (ClipParamValue::bindPreset).
DocAutoParam rebound(const DocAutoParam& lane, int32_t from, int32_t to) {
	DocAutoParam out;
	assign_values(out, to, lane, from);
	return out;
}

/// An automation value: a lane whose one node is @p offset from its clip value.
DocAutoParam automation(int64_t offset) {
	DocAutoParam lane;
	const int32_t i = lane.write_nodes().insertSorted(0).value_or(0);
	lane.write_nodes()[i].set_offset(offset);
	return lane;
}

/// The automation value of @p lane over a clip value of @p base (getValueForBase).
int32_t for_base(DocAutoParam lane, int32_t base) {
	set_clip_value(lane, 0, base);
	return getValueAtPos(LaneFrame{}, lane, 0, kLoop);
}
} // namespace

// clang-format off
describe upstream_parameter_value("#5425's ParameterValue and AutomationValue tests over the model's lanes", ${
	it("an unedited clip reads its owner's baseline, following it as it changes", _ {
		int32_t preset = 100;
		const DocAutoParam clip = clip_over(preset, preset);
		expect(clip.clip_offset).to_equal(int64_t{0});
		expect(played(preset, clip)).to_equal(100);
		preset = -200;
		expect(played(preset, clip)).to_equal(-200);
	});

	it("editing a clip's value stores an offset and leaves the baseline alone", _ {
		DocAutoParam clip = clip_over(100, 100);
		set_clip_value(clip, 100, 125);
		expect(clip.clip_offset).to_equal(int64_t{25});
		expect(played(100, clip)).to_equal(125);
	});

	it("two clips over one baseline each keep their offset when it changes", _ {
		const DocAutoParam clip = clip_over(100, 125);
		const DocAutoParam other = clip_over(100, 80);
		expect(played(110, clip)).to_equal(135);
		expect(played(110, other)).to_equal(90);
	});

	it("a clip at one extreme over a baseline at the other keeps its whole 33-bit offset", _ {
		const DocAutoParam clip = clip_over(kMax, kMin);
		expect(clip.clip_offset).to_equal(-4294967295LL);
		expect(played(kMax, clip)).to_equal(kMin);
	});

	it("a copied clip value is edited without changing the original", _ {
		const DocAutoParam clip = clip_over(100, 100);
		DocAutoParam copied = clip;
		set_clip_value(copied, 100, 200);
		expect(played(100, copied)).to_equal(200);
		expect(played(100, clip)).to_equal(100);
	});

	it("moving a clip to another baseline keeps its value, recomputing the offset", _ {
		const DocAutoParam clip = rebound(clip_over(100, 125), 100, 200);
		expect(played(200, clip)).to_equal(125);
		expect(clip.clip_offset).to_equal(int64_t{-75});
	});

	it("moving a clip to the baseline it has keeps an offset clamping hides", _ {
		DocAutoParam clip = clip_over(100, kMax);
		expect(played(200, clip)).to_equal(kMax);
		clip = rebound(clip, 200, 200);
		expect(played(0, clip)).to_equal(kMax - 100);
	});

	it("interpolating full-width offsets far into a long segment is exact", _ {
		expect(interpolate_offset(-4294967295LL, 4294967295LL, kMax - 1, kMax)).to_equal(4294967290LL);
	});

	it("automation with no offset reads its base", _ {
		const DocAutoParam value = automation(0);
		expect(for_base(value, 123)).to_equal(123);
		expect(for_base(value, -456)).to_equal(-456);
	});

	it("automation reads its offset over the base it is given, whatever it was before", _ {
		expect(for_base(automation(10), 125)).to_equal(135);
		expect(for_base(automation(10), 145)).to_equal(155);
		expect(for_base(automation(10), -50)).to_equal(-40);
		expect(for_base(automation(-20), -50)).to_equal(-70);
		expect(for_base(automation(0), -50)).to_equal(-50);
	});

	it("an automation offset spanning the whole range reads the far extreme", _ {
		expect(automation(4294967295LL).nodes()[0].offset()).to_equal(4294967295LL);
		expect(for_base(automation(4294967295LL), kMin)).to_equal(kMax);
		expect(for_base(automation(-4294967295LL), kMax)).to_equal(kMin);
	});

	it("an automation offset past a limit reads clamped and is kept whole", _ {
		expect(for_base(automation(100), kMax)).to_equal(kMax);
		expect(for_base(automation(100), 0)).to_equal(100);
		expect(for_base(automation(-100), kMin)).to_equal(kMin);
		expect(for_base(automation(-100), 0)).to_equal(-100);
	});

	it("a copied automation value reads its own offset, apart from the original", _ {
		const DocAutoParam value = automation(10);
		DocAutoParam copy = value;
		expect(for_base(copy, 200)).to_equal(210);
		copy.write_nodes()[0].set_offset(20);
		expect(for_base(value, 125)).to_equal(135);
		expect(for_base(copy, 200)).to_equal(220);
	});

	it("a ramp interpolates its offsets before adding the base and clamping", _ {
		expect(for_base(automation(interpolate_offset(-100, 100, 1, 4)), kMax)).to_equal(kMax - 50);
		expect(for_base(automation(interpolate_offset(-100, 100, 3, 4)), kMax)).to_equal(kMax);
	});

	it("a clip value clamping hides survives a move to another baseline", _ {
		const DocAutoParam clip = clip_over(100, kMin);
		expect(played(0, clip)).to_equal(kMin);
		expect(clip.clip_offset).to_equal(int64_t{kMin} - 100);
		const DocAutoParam moved = rebound(clip, 0, 0);
		expect(played(100, moved)).to_equal(kMin);
		expect(played(200, moved)).to_equal(kMin + 100);
	});

	it("a clip value past the 33-bit offset range survives detaching and rebinding, either sign", _ {
		for (const bool negative : {false, true}) {
			const int32_t original = negative ? kMax : kMin;
			const int32_t edited = negative ? kMin : kMax;
			const DocAutoParam clip = clip_over(original, edited);
			const int64_t unclamped = clip_value(edited, clip);
			const DocAutoParam detached = rebound(clip, edited, 0);
			expect(clip_value(0, detached)).to_equal(unclamped);
			const DocAutoParam back = rebound(detached, 0, edited);
			expect(clip_value(edited, back)).to_equal(unclamped);
			expect(played(original, back)).to_equal(edited);
		}
	});

	it("moving a clip to the opposite extreme keeps its unclamped value, and a later edit sets it plainly", _ {
		DocAutoParam clip = clip_over(kMin, kMax);
		const int64_t expected = clip_value(kMax, clip);
		clip = rebound(clip, kMax, kMin);
		expect(clip_value(kMin, clip)).to_equal(expected);
		clip = rebound(clip, kMin, 0);
		expect(clip_value(0, clip)).to_equal(expected);
		clip = rebound(clip, 0, kMax);
		expect(played(kMin, clip)).to_equal(kMax);
		set_clip_value(clip, kMin, -100);
		expect(played(kMin, clip)).to_equal(-100);
		expect(clip.clip_offset).to_equal(int64_t{-100} - kMin);
	});
	it("an overshooting ramp plays as it reads, held at the limit until its line comes back", _ {
		// A ramp from kMax + 1024 down to kMax - 1024 over 16 ticks: its line is above the range until tick 8.
		DocAutoParam lane;
		const int32_t first = lane.write_nodes().insertSorted(0).value_or(0);
		lane.write_nodes()[first].set_offset(int64_t{kMax} + 1024);
		lane.write_nodes()[first].set_interpolated(true);
		const int32_t second = lane.write_nodes().insertSorted(16).value_or(0);
		lane.write_nodes()[second].set_offset(int64_t{kMax} - 1024);
		lane.write_nodes()[second].set_interpolated(true);
		const LaneView view = LaneView::of(lane, 0, kFullRange);
		lane_play::PlayState state;
		(void)lane_play::seek(view, state, lane_play::Context{.pos = 0, .length = kLoop});
		(void)lane_play::tick_ticks(state, 8);
		expect(state.value).to_equal(getValueAtPos(view, 8, kLoop));
		(void)lane_play::tick_ticks(state, 4);
		expect(state.value).to_equal(getValueAtPos(view, 12, kLoop));
		expect(state.value).to_equal(kMax - 512);
	});
	it("a ramp's increment is exact for ordinary values and saturates at twice the widest offset", _ {
		constexpr int64_t limit = 2 * int64_t{std::numeric_limits<uint32_t>::max()};
		expect(lane_play::saturating_increment(123, 96)).to_equal(int64_t{123 * 96});
		expect(lane_play::saturating_increment(-123, 96)).to_equal(int64_t{-123 * 96});
		expect(lane_play::saturating_increment(kMax, kMax)).to_equal(limit);
		expect(lane_play::saturating_increment(kMin, kMax)).to_equal(-limit);
		expect(lane_play::saturating_increment(4294967295LL, 2)).to_equal(limit);
		expect(lane_play::saturating_increment(-4294967295LL, 3)).to_equal(-limit);
		expect(lane_play::saturating_increment(4294967295LL, 0)).to_equal(int64_t{0});
	});

	it("scaling by a 32-bit fraction is exact and rounds halves up beyond 64-bit products", _ {
		constexpr uint32_t kHalf = 0x80000000U;
		constexpr uint32_t kAll = std::numeric_limits<uint32_t>::max();
		expect(lane_play::multiply_by_fraction_rounded(0, kAll)).to_equal(int64_t{0});
		expect(lane_play::multiply_by_fraction_rounded(12, kHalf)).to_equal(int64_t{6});
		expect(lane_play::multiply_by_fraction_rounded(-12, kHalf)).to_equal(int64_t{-6});
		expect(lane_play::multiply_by_fraction_rounded(3LL << 55, kAll)).to_equal((3LL << 55) - (3LL << 23));
		expect(lane_play::multiply_by_fraction_rounded(-(3LL << 55), kAll)).to_equal(-(3LL << 55) + (3LL << 23));
		expect(lane_play::multiply_by_fraction_rounded((1LL << 62) + 1, kHalf)).to_equal((1LL << 61) + 1);
		expect(lane_play::multiply_by_fraction_rounded(std::numeric_limits<int64_t>::max(), kHalf))
		    .to_equal((std::numeric_limits<int64_t>::max() / 2) + 1);
		expect(lane_play::multiply_by_fraction_rounded(std::numeric_limits<int64_t>::min(), kHalf))
		    .to_equal(std::numeric_limits<int64_t>::min() / 2);
	});

	it("a block's increment between the widest offsets saturates at any tempo", _ {
		constexpr int64_t limit = 2 * int64_t{std::numeric_limits<uint32_t>::max()};
		for (const uint32_t inverse : {1U, 0x00400000U, 0x7FFFFFFFU, std::numeric_limits<uint32_t>::max()}) {
			expect(lane_play::sample_increment(int64_t{1} << 56, inverse, 128)).to_equal(limit);
			expect(lane_play::sample_increment(-(int64_t{1} << 56), inverse, 128)).to_equal(-limit);
		}
	});

	it("a block's 32-bit increment path matches the wide calculation", _ {
		auto wide = [](int64_t per_half_tick, uint32_t inverse, int32_t samples) {
			return lane_play::saturating_increment(lane_play::multiply_by_fraction_rounded(per_half_tick, inverse),
			                                       int64_t{6} * samples);
		};
		const int64_t rates[] = {0,    1,         -1,           12345,        -12345,       kMax,
		                         kMin, 1LL << 40, -(1LL << 40), 4294967295LL, -4294967295LL};
		const uint32_t inverses[] = {0, 1, 0x00400000, 0x12345678, kMax, 0x80000000U, std::numeric_limits<uint32_t>::max()};
		const int32_t samples[] = {1, 7, 128, 1024};
		for (const int64_t rate : rates) {
			for (const uint32_t inverse : inverses) {
				for (const int32_t count : samples) {
					expect(lane_play::sample_increment(rate, inverse, count)).to_equal(wide(rate, inverse, count));
				}
			}
		}
	});
});
// clang-format on

CPPSPEC_SPEC(upstream_parameter_value)
