#include "CppUTest/TestHarness.h"
#include "modulation/params/param_value.h"

TEST_GROUP(ParameterValueTests) {
	int32_t preset = 100;
	ClipParamValue clip;
	void setup() override {
		clip.setValue(preset);
		clip.bindPreset(&preset);
	}
};

// An unedited clip has no offset and reads its output's baseline directly, following the baseline as it changes, so a
// preset edit reaches every clip which hasn't adjusted the parameter.
TEST(ParameterValueTests, UneditedClipUsesPreset) {
	CHECK_EQUAL(0, clip.getOffset());
	CHECK_EQUAL(100, clip.getValue());
	preset = -200;
	CHECK_EQUAL(-200, clip.getValue());
}

// Editing a clip's value stores it as an offset from the output's baseline and leaves the baseline, which other clips
// share, untouched.
TEST(ParameterValueTests, ScalarEditDoesNotChangePreset) {
	clip.setValue(125);
	CHECK_EQUAL(100, preset);
	CHECK_EQUAL(25, clip.getOffset());
	CHECK_EQUAL(125, clip.getValue());
}

// Two clips on the same baseline keep their own adjustments when it changes: each moves by the baseline's change,
// rather than one clip's edit leaking into the other or being lost.
TEST(ParameterValueTests, SharedPresetChangePreservesIndependentClipOffsets) {
	ClipParamValue other;
	other.setValue(preset);
	other.bindPreset(&preset);
	clip.setValue(125);
	other.setValue(80);
	preset = 110;
	CHECK_EQUAL(135, clip.getValue());
	CHECK_EQUAL(90, other.getValue());
}

// A clip at one extreme of the range over a baseline at the other needs a 33-bit offset, which is kept whole; cut to 32
// bits it would wrap, and the clip would read a value near the wrong extreme.
TEST(ParameterValueTests, FullWidthClipDifferencesAreRetained) {
	preset = INT32_MAX;
	clip.setValue(INT32_MIN);
	CHECK_EQUAL(-4294967295LL, clip.getOffset());
	CHECK_EQUAL(INT32_MIN, clip.getValue());
}

// A copy of a clip's value, as a duplicated clip takes, can be edited without changing the original clip's value.
TEST(ParameterValueTests, ReboundCopyHasIndependentClipValue) {
	ClipParamValue copiedClip = clip;
	copiedClip.setValue(200);
	CHECK_EQUAL(200, copiedClip.getValue());
	CHECK_EQUAL(100, clip.getValue());
}

// Binding a clip's value to a different baseline (ClipParamValue::bindPreset()) keeps the value the clip had,
// recomputing its offset, so moving the clip to another baseline doesn't change what it plays.
TEST(ParameterValueTests, BindingDifferentPresetPreservesClipValue) {
	int32_t replacement = 200;
	clip.setValue(125);
	clip.bindPreset(&replacement);
	CHECK_EQUAL(125, clip.getValue());
	CHECK_EQUAL(-75, clip.getOffset());
}

// Rebinding a clip to the baseline it already has changes nothing, so an offset partly hidden by clamping survives:
// collapsing it to the clamped value would leave the clip short of its edit once the baseline came back down.
TEST(ParameterValueTests, RebindingSamePresetPreservesClippedOvershoot) {
	clip.setValue(INT32_MAX);
	preset += 100;
	CHECK_EQUAL(INT32_MAX, clip.getValue());
	clip.bindPreset(&preset);
	preset -= 200;
	CHECK_EQUAL(INT32_MAX - 100, clip.getValue());
}

// Interpolating between full-width node offsets far into a very long segment (interpolateAutomationOffset()) gives the
// exact offset; multiplying the distance by the elapsed time directly would overflow 64 bits and make the curve jump.
TEST(ParameterValueTests, InterpolationDoesNotOverflowOnLongFullWidthCurves) {
	CHECK_EQUAL(4294967290LL, interpolateAutomationOffset(-4294967295LL, 4294967295LL, INT32_MAX - 1, INT32_MAX));
}

// An automation step multiplied by the half ticks played (saturatingAutomationIncrement()) is exact for ordinary values
// and clamps, rather than wraps, at twice the widest offset, so even a full-width ramp can reach its end. A wrapped
// increment would send the value the wrong way.
TEST(ParameterValueTests, SaturatingPlaybackIncrementRetainsWideEndpoints) {
	constexpr int64_t limit = 2 * int64_t{UINT32_MAX};
	CHECK_EQUAL(123 * 96, saturatingAutomationIncrement(123, 96));
	CHECK_EQUAL(-123 * 96, saturatingAutomationIncrement(-123, 96));
	CHECK_EQUAL(limit, saturatingAutomationIncrement(INT32_MAX, INT32_MAX));
	CHECK_EQUAL(-limit, saturatingAutomationIncrement(INT32_MIN, INT32_MAX));
	CHECK_EQUAL(limit, saturatingAutomationIncrement(4294967295LL, 2));
	CHECK_EQUAL(-limit, saturatingAutomationIncrement(-4294967295LL, 3));
	CHECK_EQUAL(0, saturatingAutomationIncrement(4294967295LL, 0));
}

// Scaling a value by a 32-bit fraction (multiplyByFractionRounded()) is exact and rounds halves up, even where the
// product needs more than 64 bits, as for a steep ramp between distant node offsets; an overflowed product would give
// the ramp a wildly wrong rate.
TEST(ParameterValueTests, FractionMultiplyIsExactBeyondSixtyFourBitProducts) {
	CHECK_EQUAL(0, multiplyByFractionRounded(0, UINT32_MAX));
	CHECK_EQUAL(6, multiplyByFractionRounded(12, 0x80000000U));
	CHECK_EQUAL(-6, multiplyByFractionRounded(-12, 0x80000000U));
	// 3 * 2^55 * (2^32 - 1) / 2^32 is exact.
	CHECK_EQUAL((3LL << 55) - (3LL << 23), multiplyByFractionRounded(3LL << 55, UINT32_MAX));
	CHECK_EQUAL(-(3LL << 55) + (3LL << 23), multiplyByFractionRounded(-(3LL << 55), UINT32_MAX));
	// A half rounds up.
	CHECK_EQUAL((1LL << 61) + 1, multiplyByFractionRounded((1LL << 62) + 1, 0x80000000U));
	CHECK_EQUAL(INT64_MAX / 2 + 1, multiplyByFractionRounded(INT64_MAX, 0x80000000U));
	CHECK_EQUAL(INT64_MIN / 2, multiplyByFractionRounded(INT64_MIN, 0x80000000U));
}

// A ramp between the most distant offsets a node can store, over a single half tick, saturates to the widest increment
// in its direction at any tempo (automationSampleIncrement()) instead of overflowing and ramping the wrong way.
TEST(ParameterValueTests, SampleIncrementSaturatesForTheWidestNodeOffsets) {
	constexpr int64_t limit = 2 * int64_t{UINT32_MAX};
	// A ramp between the extreme stored offsets over one half-tick, at any tempo.
	for (uint32_t inverse : {1U, 0x00400000U, 0x7FFFFFFFU, UINT32_MAX}) {
		CHECK_EQUAL(limit, automationSampleIncrement(int64_t{1} << 56, inverse, 128));
		CHECK_EQUAL(-limit, automationSampleIncrement(-(int64_t{1} << 56), inverse, 128));
	}
}

// The per-block automation increment's fast 32-bit path (automationSampleIncrement()) gives exactly what the general
// wide calculation does across rates, tempos and block sizes, so a ramp renders the same whichever path it takes.
TEST(ParameterValueTests, SampleIncrementMatchesTheWideCalculation) {
	auto wide = [](int64_t per_half_tick, uint32_t inverse, int32_t num_samples) {
		return saturatingAutomationIncrement(multiplyByFractionRounded(per_half_tick, inverse),
		                                     int64_t{6} * num_samples);
	};
	const int64_t rates[] = {0,         1,         -1,           12345,        -12345,       INT32_MAX,
	                         INT32_MIN, 1LL << 40, -(1LL << 40), 4294967295LL, -4294967295LL};
	const uint32_t inverses[] = {0, 1, 0x00400000, 0x12345678, INT32_MAX, 0x80000000U, UINT32_MAX};
	const int32_t samples[] = {1, 7, 128, 1024};
	for (int64_t rate : rates) {
		for (uint32_t inverse : inverses) {
			for (int32_t num_samples : samples) {
				CHECK_EQUAL(wide(rate, inverse, num_samples), automationSampleIncrement(rate, inverse, num_samples));
			}
		}
	}
}

TEST_GROUP(AutomationValueTests) {
	AutoParamValue value;
};

// Automation with no offset reads exactly the base it's given, since automation is relative to the clip's value.
TEST(AutomationValueTests, ZeroOffsetFollowsSuppliedBase) {
	CHECK_EQUAL(0, value.getOffset());
	CHECK_EQUAL(123, value.getValueForBase(123));
	CHECK_EQUAL(-456, value.getValueForBase(-456));
}

// An automation value's cached evaluation is redone when its base or offset changes; a stale one would make automation
// ignore edits to the clip value or baseline beneath it.
TEST(AutomationValueTests, CachedValueTracksBaseAndOffsetChanges) {
	value.setOffsetForBase(10, 125);
	CHECK_EQUAL(135, value.getValueForBase(125));
	CHECK_EQUAL(135, value.getValueForBase(125));
	CHECK_EQUAL(155, value.getValueForBase(145));
	CHECK_EQUAL(-40, value.getValueForBase(-50));
	value.setOffsetForBase(-20, -50);
	CHECK_EQUAL(-70, value.getValueForBase(-50));
	value.setOffsetForBase(0, -50);
	CHECK_EQUAL(-50, value.getValueForBase(-50));
}

// An automation offset spanning the whole range, from a base at one extreme to a value at the other, is kept whole and
// reads the far extreme exactly.
TEST(AutomationValueTests, FullWidthDifferencesAreRetained) {
	value.setOffsetForBase(4294967295LL, INT32_MIN);
	CHECK_EQUAL(4294967295LL, value.getOffset());
	CHECK_EQUAL(INT32_MAX, value.getValueForBase(INT32_MIN));
	value.setOffsetForBase(-4294967295LL, INT32_MAX);
	CHECK_EQUAL(INT32_MIN, value.getValueForBase(INT32_MAX));
}

// An automation offset taking the value past a limit reads clamped but is kept in full, so with a base further from the
// limit the automation still sits the same distance from it.
TEST(AutomationValueTests, OvershootSurvivesClamping) {
	value.setOffsetForBase(100, INT32_MAX);
	CHECK_EQUAL(INT32_MAX, value.getValueForBase(INT32_MAX));
	CHECK_EQUAL(100, value.getValueForBase(0));
	value.setOffsetForBase(-100, INT32_MIN);
	CHECK_EQUAL(INT32_MIN, value.getValueForBase(INT32_MIN));
	CHECK_EQUAL(-100, value.getValueForBase(0));
}

// A copied automation value evaluates against its own base and offset, and changing the copy leaves the original's
// value alone, so a cloned curve doesn't share its source's cached result.
TEST(AutomationValueTests, CopiedCacheUsesItsOwnBaseAndOffset) {
	value.setOffsetForBase(10, 125);
	AutoParamValue copy = value;
	CHECK_EQUAL(210, copy.getValueForBase(200));
	copy.setOffsetForBase(20, 200);
	CHECK_EQUAL(135, value.getValueForBase(125));
	CHECK_EQUAL(220, copy.getValueForBase(200));
}

// A ramp's offset is interpolated between its nodes before the base is added and the result clamped, so near a limit
// the ramp keeps its shape until it reaches the limit; clamping the nodes' values first would bend it.
TEST(AutomationValueTests, InterpolationPrecedesClamping) {
	value.setOffsetForBase(interpolateAutomationOffset(-100, 100, 1, 4), INT32_MAX);
	CHECK_EQUAL(INT32_MAX - 50, value.getValueForBase(INT32_MAX));
	value.setOffsetForBase(interpolateAutomationOffset(-100, 100, 3, 4), INT32_MAX);
	CHECK_EQUAL(INT32_MAX, value.getValueForBase(INT32_MAX));
}

// A clip adjustment partly hidden by clamping survives replacing its zero baseline with the permanent zero baseline
// (ClipParamValue::detachZeroPreset()) and then binding to a new one, so the clip's edit isn't cut to what was audible.
TEST(ParameterValueTests, RebindingPreservesSaturatedClipAdjustment) {
	int32_t preset = 100;
	ClipParamValue value;
	value.bindPreset(&preset);
	value.setValue(INT32_MIN);
	preset = 0;
	CHECK_EQUAL(INT32_MIN, value.getValue());
	value.detachZeroPreset();
	CHECK_EQUAL(int64_t{INT32_MIN} - 100, value.getOffset());
	int32_t replacement = 0;
	value.bindPreset(&replacement);
	replacement = 100;
	CHECK_EQUAL(INT32_MIN, value.getValue());
	replacement = 200;
	CHECK_EQUAL(INT32_MIN + 100, value.getValue());
}

// Unbinding and rebinding a clip whose unclamped value lies beyond the 33-bit offset range, above or below, keeps that
// value exactly, so restoring the original baseline restores the clip's edit at the opposite extreme.
TEST(ParameterValueTests, DetachingFullWidthAdjustmentRetainsBothSigns) {
	for (bool negative : {false, true}) {
		int32_t original = negative ? INT32_MAX : INT32_MIN;
		int32_t edited = negative ? INT32_MIN : INT32_MAX;
		preset = original;
		clip.setValue(edited);
		preset = edited;
		int64_t unclamped = clip.getUnclampedValue();
		clip.bindPreset(nullptr);
		CHECK_EQUAL(unclamped, clip.getUnclampedValue());
		clip.bindPreset(&preset);
		CHECK_EQUAL(unclamped, clip.getUnclampedValue());
		preset = original;
		CHECK_EQUAL(edited, clip.getValue());
	}
}

// Rebinding to a baseline at the opposite extreme, and detaching, keep a clip's unclamped value even when its offset
// needs the extended representation, and a later ordinary edit leaves that representation cleanly; otherwise the offset
// would be misread and the clip would play the wrong value.
TEST(ParameterValueTests, RebindingToOppositeExtremePreservesUnclampedValue) {
	preset = INT32_MIN;
	clip.setValue(INT32_MAX);
	preset = INT32_MAX;
	int64_t expected = clip.getUnclampedValue();
	int32_t other = INT32_MIN;
	clip.bindPreset(&other);
	CHECK_EQUAL(expected, clip.getUnclampedValue());
	clip.bindPreset(nullptr);
	clip.detachZeroPreset();
	CHECK_EQUAL(expected, clip.getUnclampedValue());
	clip.bindPreset(&preset);
	preset = INT32_MIN;
	CHECK_EQUAL(INT32_MAX, clip.getValue());
	// A regular edit must leave the extended representation cleanly.
	clip.setValue(-100);
	CHECK_EQUAL(-100, clip.getValue());
	CHECK_EQUAL(int64_t{-100} - INT32_MIN, clip.getOffset());
}

// Advancing automation's current value by a playback step (AutoParamValue::advanceCurrent()) gives the same value and
// offset as evaluating afresh, including at and across the limits, so the fast playback path never drifts from what a
// full read would give.
TEST(ParameterValueTests, AdvancingACurrentValueMatchesFullEvaluation) {
	constexpr int32_t bases[] = {INT32_MIN, -1000, 0, 1000, INT32_MAX};
	constexpr int64_t offsets[] = {-int64_t{UINT32_MAX}, -5000, -1, 0, 1, 5000, int64_t{UINT32_MAX}};
	constexpr int32_t increments[] = {INT32_MIN, -70000, -1, 1, 70000, INT32_MAX};
	for (int32_t base : bases) {
		for (int64_t offset : offsets) {
			for (int32_t increment : increments) {
				AutoParamValue fast;
				AutoParamValue full;
				fast.setOffsetForBase(offset, base);
				full.setOffsetForBase(offset + increment, base);
				// The fast path continues from the evaluation that the reader last saw.
				LONGS_EQUAL(full.getValueForBase(base), fast.advanceCurrent(increment));
				CHECK(full.getOffset() == fast.getOffset());
				LONGS_EQUAL(full.getValueForBase(base), fast.getValueForBase(base));
			}
		}
	}
}

// Saving a preset rebases the shared baseline to the clip's effective value, and shifting the undo history by the same
// amount (Output::rebasePresetHistory()) lets undoing an earlier linked edit restore the clip's value from before it;
// the unshifted baseline would restore the wrong value.
TEST(ParameterValueTests, RebasedLinkedUndoRestoresTheEffectiveValue) {
	int32_t preset = 100;
	ClipParamValue clip;
	clip.bindPreset(&preset);
	clip.setValue(125);
	// A linked edit moves the shared baseline; the undo record holds the old absolute baseline.
	int32_t undo_baseline = preset;
	preset = 110;
	LONGS_EQUAL(135, clip.getValue());
	// Saving the preset rebases to the saved value, preserving the effective value.
	int32_t saved = clip.getValue();
	clip.preserveBeforePresetChange(&preset, saved);
	int64_t difference = int64_t{saved} - preset;
	preset = saved;
	LONGS_EQUAL(135, clip.getValue());
	// The history shift (Output::rebasePresetHistory) keeps the undo meaningful.
	undo_baseline = ClipParamValue::resolve(int64_t{undo_baseline} + difference);
	preset = undo_baseline;
	LONGS_EQUAL(125, clip.getValue());
}
