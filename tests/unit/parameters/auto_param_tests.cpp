#include "CppUTest/TestHarness.h"
#include "memory/general_memory_allocator.h"
#include "mocks/attribute_io.h"
#include "mocks/memory.h"
#include "modulation/automation/auto_param.h"
#include "modulation/automation/auto_param_data.h"
#include "modulation/params/param_node.h"
#include "modulation/params/patch_cable_preset_values.h"
#include "playback/tempo.h"
#include "storage/preset_save_values.h"
#include <array>

TEST_GROUP(AutoParamTests) {
	int32_t preset = 100;
	ClipParamValue clip;
	AutoParamData param;

	void setup() override {
		clip.setValue(preset);
		clip.bindPreset(&preset);
		param.bindClipValue(&clip);
		clip.setValue(125);
	}

	void teardown() override {
		param.deleteAutomationBasicForSetup();
	}

	void addCurve() {
		CHECK(param.setNodeAtPos(0, 135, false) >= 0);
		CHECK(param.setNodeAtPos(16, 155, true) >= 0);
	}
};

// A curve copied for saving onto a clip value detached from its baseline (AutoParamSnapshot) writes the same layered
// string the live parameter did when copied, even if the baseline changes or playback moves the live curve during the
// write: a song file could otherwise pair a clip value and curve from different moments.
TEST(AutoParamTests, CopiedCurveIsWrittenAgainstADetachedClipValue) {
	int32_t baseline = 100;
	ClipParamValue live_clip;
	live_clip.bindPreset(&baseline);
	live_clip.setValue(120);
	AutoParam live;
	live.bindClipValue(&live_clip);
	CHECK(live.setNodeAtPos(0, 130, false) >= 0);
	CHECK(live.setNodeAtPos(16, 170, true) >= 0);
	CHECK(live.grabValueFromPos(0, 32));
	MemorySerializer expected;
	live.writeLayeredToFile(expected);
	ClipParamValue copy = live_clip;
	copy.bindPreset(nullptr);
	AutoParam curve;
	curve.bindClipValue(&copy);
	curve.cloneFrom(&live, true);
	// Neither a baseline change nor playback during the write changes what's written.
	baseline = 300;
	parameterBaselinesChanged();
	CHECK(live.grabValueFromPos(8, 32));
	MemorySerializer written;
	curve.writeLayeredToFile(written);
	STRCMP_EQUAL(expected.bytes.c_str(), written.bytes.c_str());
}

// A parameter without automation takes its value from its clip value and follows each change to it; otherwise a clip's
// edits to the parameter wouldn't reach the sound.
TEST(AutoParamTests, UnautomatedValueFollowsClipScalar) {
	CHECK_EQUAL(125, param.getCurrentValue());
	clip.setValue(145);
	CHECK_EQUAL(145, param.getCurrentValue());
}

// Automation nodes are stored as offsets from the clip value rather than as absolute values, so the curve can follow a
// later change to the clip value or to the baseline beneath it.
TEST(AutoParamTests, NodesStoreOffsetsFromClipScalar) {
	addCurve();
	CHECK_EQUAL(10, param.editNodes().getElement(0)->offset);
	CHECK_EQUAL(30, param.editNodes().getElement(1)->offset);
}

// Interpolating between relative nodes gives the absolute value between them, and playback taking that value sets the
// parameter's current value while leaving its clip value, which the nodes are relative to, unchanged.
TEST(AutoParamTests, InterpolatesRelativeNodes) {
	addCurve();
	// The same core evaluator is called by the model-stack playback wrapper.
	CHECK_EQUAL(145, param.getValueAtPos(8, 32));
	CHECK(param.grabValueFromPos(8, 32));
	CHECK_EQUAL(145, param.getCurrentValue());
	CHECK_EQUAL(125, param.getClipValue());
}

// Changing the clip value shifts the whole automated curve by the same amount without rewriting any node, so editing an
// automated parameter moves its curve rather than flattening or distorting it.
TEST(AutoParamTests, ClipScalarChangeShiftsCurveWithoutRewritingNodes) {
	addCurve();
	clip.setValue(145);
	CHECK_EQUAL(165, param.getValueAtPos(8, 32));
	CHECK_EQUAL(10, param.editNodes().getElement(0)->offset);
	CHECK_EQUAL(30, param.editNodes().getElement(1)->offset);
}

// A change to the output's baseline moves the clip value and its automated curve with it, leaving the nodes' stored
// offsets untouched, so a preset edit reaches every clip's automation.
TEST(AutoParamTests, PresetChangeShiftsCurveWithoutRewritingNodes) {
	addCurve();
	preset = 110;
	CHECK_EQUAL(135, param.getClipValue());
	CHECK_EQUAL(155, param.getValueAtPos(8, 32));
	CHECK_EQUAL(10, param.editNodes().getElement(0)->offset);
}

// Setting the clip value back to the baseline keeps the automation, now relative to the baseline: returning a clip to
// its preset's value mustn't delete or flatten its curve.
TEST(AutoParamTests, RestoringScalarToPresetRetainsRelativeCurve) {
	addCurve();
	clip.setValue(preset);
	CHECK_EQUAL(120, param.getValueAtPos(8, 32));
	CHECK_EQUAL(2, param.editNodes().getNumElements());
}

// Deleting automation returns the parameter to its clip value, discarding the value playback last took from the curve,
// so clearing automation doesn't leave the parameter stuck where the curve happened to be.
TEST(AutoParamTests, DeleteAutomationRestoresScalarFromBeforeAutomation) {
	addCurve();
	param.grabValueFromPos(8, 32);
	param.deleteAutomationBasicForSetup();
	CHECK_FALSE(param.isAutomated());
	CHECK_EQUAL(125, param.getCurrentValue());
	CHECK_EQUAL(0, param.getAutomationOffset());
}

// The legacy parameter string holds the value playback last took from the curve, then each node as an absolute value
// with its position and interpolation flag, the form existing files use, rather than the offsets held in memory.
TEST(AutoParamTests, WritesEvaluatedValueAndAbsoluteNodes) {
	addCurve();
	param.grabValueFromPos(8, 32);
	MemorySerializer writer;
	param.writeToFile(writer, true);
	STRCMP_EQUAL("0x0000009100000087000000000000009B80000010", writer.bytes.c_str());
}

// Reading the legacy string's absolute nodes, then restoring the clip value saved separately
// (AutoParamData::setClipValueKeepingCurve()), gives back the relative nodes and values the parameter had when written,
// so a song saved in that form loads with its automation unchanged.
TEST(AutoParamTests, ReadingAbsoluteNodesAndRestoringScalarReconstructsOffsets) {
	MemoryDeserializer reader;
	reader.bytes = "0x0000009100000087000000000000009B80000010";
	CHECK(param.readFromFile(reader, 32) == Error::NONE);
	param.setClipValueKeepingCurve(125);
	CHECK_EQUAL(145, param.getCurrentValue());
	CHECK_EQUAL(125, param.getClipValue());
	CHECK_EQUAL(10, param.editNodes().getElement(0)->offset);
	CHECK_EQUAL(30, param.editNodes().getElement(1)->offset);
	CHECK_EQUAL(145, param.getValueAtPos(8, 32));
}

// A value written in decimal, as older files have it, reads as the parameter's value and removes any automation already
// there, e.g. on a cloned parameter manager being overwritten, which would otherwise keep a curve the file lacks.
TEST(AutoParamTests, ReadsLegacyDecimalScalarAndRemovesExistingCurve) {
	addCurve();
	MemoryDeserializer reader;
	reader.bytes = "-12345";
	CHECK(param.readFromFile(reader, 32) == Error::NONE);
	CHECK_EQUAL(-12345, param.getCurrentValue());
	CHECK_FALSE(param.isAutomated());
}

struct BoundParamData {
	ClipParamValue clipValue;
	AutoParamData param;
	BoundParamData() { param.bindClipValue(&clipValue); }
};

TEST_GROUP(BoundParamDataTests) {
	int32_t preset = 100;
	BoundParamData original;
	BoundParamData copy;

	void setup() override {
		original.clipValue.bindPreset(&preset);
		original.clipValue.setValue(125);
		copy.clipValue.bindPreset(&preset);
	}
	void teardown() override {
		original.param.deleteAutomationBasicForSetup();
		copy.param.deleteAutomationBasicForSetup();
	}
};

// A cloned parameter owns its own nodes and follows its own clip value: changing the copy's clip value or deleting its
// curve leaves the original's untouched, as a clip copied from another must be independent of it.
TEST(BoundParamDataTests, AutoParamCloneOwnsIndependentCurveAndScalar) {
	CHECK(original.param.setNodeAtPos(0, 135, false) >= 0);
	CHECK(original.param.setNodeAtPos(16, 155, true) >= 0);
	copy.param.cloneFrom(&original.param, true);
	CHECK(copy.param.editNodes().getElement(0) != original.param.editNodes().getElement(0));
	copy.clipValue.setValue(150);
	CHECK_EQUAL(170, copy.param.getValueAtPos(8, 32));
	CHECK_EQUAL(145, original.param.getValueAtPos(8, 32));
	copy.param.deleteAutomationBasicForSetup();
	CHECK_EQUAL(150, copy.param.getCurrentValue());
	CHECK_TRUE(original.param.isAutomated());
}

// Interpolation from the last node to the first wraps across the loop end, so automation ramps smoothly from the end of
// a clip back to its start rather than jumping.
TEST(AutoParamTests, InterpolatesAcrossLoopBoundary) {
	CHECK(param.setNodeAtPos(4, 135, true) >= 0);
	CHECK(param.setNodeAtPos(20, 155, true) >= 0);
	CHECK_EQUAL(140, param.getValueAtPos(0, 32));
	CHECK_EQUAL(145, param.getValueAtPos(28, 32));
	CHECK_EQUAL(135, param.getValueAtPos(4, 32));
}

// On a timeline without a loop (an infinite length), the value before the first node is the first node's and after the
// last node the last node's, rather than interpolating towards a wrap which never comes.
TEST(AutoParamTests, InfiniteTimelineHoldsEndpointsOutsideCurve) {
	CHECK(param.setNodeAtPos(4, 135, true) >= 0);
	CHECK(param.setNodeAtPos(20, 155, true) >= 0);
	CHECK_EQUAL(135, param.getValueAtPos(0, INT32_MAX));
	CHECK_EQUAL(155, param.getValueAtPos(28, INT32_MAX));
}

// Exactly at a stepped (non-interpolated) node, forward playback takes the node's new value and reverse playback the
// value before it, so a clip played backwards steps at the same place as forwards.
TEST(AutoParamTests, ReversePlaybackSelectsLeftValueAtSteppedNode) {
	CHECK(param.setNodeAtPos(0, 135, false) >= 0);
	CHECK(param.setNodeAtPos(16, 155, false) >= 0);
	CHECK_EQUAL(155, param.getValueAtPos(16, 32, false));
	CHECK_EQUAL(135, param.getValueAtPos(16, 32, true));
}

// After its automation is deleted, the parameter stays bound to its clip value and follows baseline changes, and a
// curve recorded afterwards is relative to that clip value again; otherwise a parameter whose automation was cleared
// would stop following its preset.
TEST(AutoParamTests, DeletingAndRecreatingCurveRetainsClipBinding) {
	addCurve();
	param.grabValueFromPos(8, 32);
	param.deleteAutomationBasicForSetup();
	POINTERS_EQUAL(nullptr, param.editNodes().get());
	preset = 110;
	CHECK_EQUAL(135, param.getCurrentValue());
	CHECK(param.setNodeAtPos(0, 155, false) >= 0);
	param.grabValueFromPos(0, 32);
	CHECK_EQUAL(155, param.getCurrentValue());
	CHECK_EQUAL(20, param.getAutomationOffset());
	param.deleteAutomationBasicForSetup();
	CHECK_EQUAL(135, param.getCurrentValue());
}

// A parameter without a clip value, as MIDI and unbound patch cables use, holds any 32-bit value, including both
// extremes, without allocating curve storage, so an unautomated parameter costs no memory for it.
TEST(AutoParamTests, UnboundParametersKeepFullWidthValuesWithoutAllocating) {
	AutoParamData standalone;
	standalone.setCurrentValueBasicForSetup(INT32_MIN);
	CHECK_EQUAL(INT32_MIN, standalone.getCurrentValue());
	POINTERS_EQUAL(nullptr, standalone.editNodes().get());
	standalone.setCurrentValueBasicForSetup(INT32_MAX);
	CHECK_EQUAL(INT32_MAX, standalone.getCurrentValue());
	POINTERS_EQUAL(nullptr, standalone.editNodes().get());
}

// Undo and redo swap the parameter's curve and clip value with the recorded ones, each restoring exactly what was
// recorded, while the parameter stays bound to its clip value, so a value restored still follows a later baseline
// change.
TEST(AutoParamTests, UndoAndRedoSwapCurveOwnershipWithoutLosingScalarBinding) {
	addCurve();
	param.grabValueFromPos(8, 32);
	AutoParamState state;
	state.value = 99;
	state.clipValue = 99;
	state.nodeBase = 99;
	param.swapStateBasicForSetup(&state);
	CHECK_FALSE(param.isAutomated());
	CHECK_EQUAL(99, param.getCurrentValue());
	CHECK_EQUAL(2, state.nodes.getNumElements());
	preset = 110;
	CHECK_EQUAL(109, param.getCurrentValue());
	param.swapStateBasicForSetup(&state);
	CHECK(param.isAutomated());
	CHECK_EQUAL(125, param.getClipValue());
	CHECK_EQUAL(145, param.getCurrentValue());
	CHECK_EQUAL(10, param.editNodes().getElement(0)->offset);
	CHECK_EQUAL(30, param.editNodes().getElement(1)->offset);
	param.swapStateBasicForSetup(&state);
	CHECK_FALSE(param.isAutomated());
	CHECK_EQUAL(109, param.getCurrentValue());
}

// A clone takes its source's current value from the curve, then follows its own clip value: a change to the copy's clip
// value shifts only the copy, and deleting its automation returns it to its own clip value.
TEST(BoundParamDataTests, ClonePreservesEvaluatedCurveAndIndependentScalar) {
	CHECK(original.param.setNodeAtPos(0, 135, false) >= 0);
	CHECK(original.param.setNodeAtPos(16, 155, true) >= 0);
	original.param.grabValueFromPos(8, 32);
	copy.param.cloneFrom(&original.param, true);
	CHECK_EQUAL(145, copy.param.getCurrentValue());
	copy.clipValue.setValue(160);
	CHECK_EQUAL(180, copy.param.getCurrentValue());
	CHECK_EQUAL(145, original.param.getCurrentValue());
	copy.param.deleteAutomationBasicForSetup();
	CHECK_EQUAL(160, copy.param.getCurrentValue());
}

// Reading a parameter for its clip value (AutoParamData::getValueForClip()), as a collection does, gives the curve's
// value shifted to the current clip value and baseline, even after a baseline change nobody announced, and the clip
// value itself once automation is deleted, so no cache needs invalidating first.
TEST(AutoParamTests, CollectionReadFollowsBaseChangesWithoutCacheInvalidation) {
	CHECK_EQUAL(125, param.getValueForClip(clip.getValue()));
	addCurve();
	param.grabValueFromPos(8, 32);
	CHECK_EQUAL(145, param.getValueForClip(clip.getValue()));
	preset = 110;
	CHECK_EQUAL(155, param.getValueForClip(clip.getValue()));
	clip.setValue(160);
	CHECK_EQUAL(180, param.getValueForClip(clip.getValue()));
	param.deleteAutomationBasicForSetup();
	CHECK_EQUAL(160, param.getValueForClip(clip.getValue()));
}

// A render read of an automated parameter (AutoParamData::getValueForRender()) follows an announced baseline change
// (parameterBaselinesChanged()) and a clip value change, which announces itself, rather than reusing the curve's value
// evaluated before; a stale evaluation would play the curve at the old preset or clip value.
TEST(AutoParamTests, RenderReadReusesCurveValueUntilABaselineChanges) {
	addCurve();
	param.grabValueFromPos(8, 32);
	CHECK_EQUAL(145, param.getValueForRender());
	CHECK_EQUAL(145, param.getCurrentValue());
	// Baseline storage is written directly, then announced.
	preset = 110;
	parameterBaselinesChanged();
	CHECK_EQUAL(155, param.getValueForRender());
	CHECK_EQUAL(155, param.getCurrentValue());
	// Clip value edits announce themselves.
	clip.setValue(160);
	CHECK_EQUAL(180, param.getValueForRender());
	CHECK_EQUAL(180, param.getCurrentValue());
}

// A control's edit of a clip value written without announcing it (ClipParamValue::setValueForOwner()) updates just its
// parameter's render value and its collection's slot, with or without a curve, and leaves the global versions alone, so
// other collections, e.g. other playing tracks', don't all resolve their values again.
TEST(AutoParamTests, OwnerClipValueEditUpdatesOnlyItsParameter) {
	addCurve();
	param.grabValueFromPos(8, 32);
	int32_t slot = param.getValueForRender();
	CHECK_EQUAL(145, slot);
	uint32_t baseline = parameter_baseline_epoch;
	uint32_t version = parameter_value_epoch;
	// A control writes the value without announcing it, then its collection updates just this parameter.
	clip.setValueForOwner(160);
	param.clipValueChangedLocally(&slot);
	CHECK_EQUAL(180, slot);
	CHECK_EQUAL(180, param.getValueForRender());
	CHECK_EQUAL(180, param.getCurrentValue());
	CHECK_EQUAL(baseline, parameter_baseline_epoch);
	CHECK_EQUAL(version, parameter_value_epoch);
	// Without a curve, the resolved value is the clip value.
	param.deleteAutomationBasicForSetup();
	clip.setValueForOwner(130);
	param.clipValueChangedLocally(&slot);
	CHECK_EQUAL(130, slot);
	CHECK_EQUAL(130, param.getCurrentValue());
}

// Outside a playback scope, playback taking a value from the curve, a clip value edit and an announced baseline change
// each advance the value version, so collections know to refresh their resolved render values rather than render stale
// ones.
TEST(AutoParamTests, ValueChangesOutsidePlaybackAdvanceTheValueVersion) {
	addCurve();
	uint32_t version = parameter_value_epoch;
	param.grabValueFromPos(0, 32);
	CHECK(parameter_value_epoch != version);
	version = parameter_value_epoch;
	clip.setValue(130);
	CHECK(parameter_value_epoch != version);
	version = parameter_value_epoch;
	parameterBaselinesChanged();
	CHECK(parameter_value_epoch != version);
}

// Within a collection's playback scope (ParameterPlaybackScope), the parameter it advances writes its new value to the
// collection's slot without advancing the value version, as does a node added without changing its value, while any
// other parameter's change is still announced. Once the scope ends, the parameter's changes are announced again;
// otherwise each tick would make every collection refresh, or a change would be missed.
TEST(AutoParamTests, PlaybackScopeWritesItsParameterWithoutAdvancingTheVersion) {
	addCurve();
	param.grabValueFromPos(0, 32);
	ClipParamValue other_clip;
	other_clip.setValue(10);
	AutoParamData other;
	other.bindClipValue(&other_clip);
	CHECK(other.setNodeAtPos(0, 20, false) >= 0);
	int32_t slot = 0;
	{
		ParameterPlaybackScope scope(param, &slot);
		uint32_t version = parameter_value_epoch;
		param.grabValueFromPos(8, 32);
		CHECK_EQUAL(version, parameter_value_epoch);
		CHECK_EQUAL(145, slot);
		CHECK_EQUAL(slot, param.getValueForRender());
		// Any other parameter changing still announces itself.
		other.grabValueFromPos(0, 32);
		CHECK(parameter_value_epoch != version);
		// A structural edit of a curve which keeps nodes leaves its current value, so it announces nothing, e.g.
		// each node a knob turn records.
		version = parameter_value_epoch;
		CHECK(param.setNodeAtPos(24, 150, false) >= 0);
		CHECK_EQUAL(version, parameter_value_epoch);
		CHECK_EQUAL(slot, param.getValueForRender());
	}
	uint32_t version = parameter_value_epoch;
	param.grabValueFromPos(0, 32);
	CHECK(parameter_value_epoch != version);
	other.deleteAutomationBasicForSetup();
}

// When a nested playback scope ends, the outer scope's parameter again writes its own slot without announcing a change;
// otherwise its later values would be missing from its collection's render values. A scope without a slot exempts its
// parameter's changes from announcement without writing any slot.
TEST(AutoParamTests, NestedPlaybackScopesRestoreTheOuterParameter) {
	addCurve();
	// A standalone value, as MIDI and unbound cables use.
	AutoParamData other;
	int32_t outer_slot = 0;
	int32_t inner_slot = 0;
	ParameterPlaybackScope outer(param, &outer_slot);
	{
		ParameterPlaybackScope inner(other, &inner_slot);
		other.setCurrentValueBasicForSetup(40);
		CHECK_EQUAL(40, inner_slot);
	}
	uint32_t version = parameter_value_epoch;
	param.setCurrentValueBasicForSetup(70);
	CHECK_EQUAL(version, parameter_value_epoch);
	CHECK_EQUAL(70, outer_slot);
	// A null slot exempts the change without recording it.
	ParameterPlaybackScope unrendered(other, nullptr);
	other.setCurrentValueBasicForSetup(50);
	CHECK_EQUAL(version, parameter_value_epoch);
	CHECK_EQUAL(40, inner_slot);
}

// A curve left allocated without nodes, as an edit may briefly leave one, renders the clip value rather than the value
// last evaluated from its deleted nodes.
TEST(AutoParamTests, RenderReadOfAnEmptiedCurveFollowsTheClipValue) {
	addCurve();
	param.grabValueFromPos(8, 32);
	CHECK_EQUAL(145, param.getValueForRender());
	// An edit may briefly leave an allocated curve without nodes.
	param.editNodes().deleteAtIndex(0, param.nodeCount(), false);
	CHECK(param.nodeStorageIdentity() != nullptr);
	CHECK_EQUAL(125, param.getValueForRender());
}

// After a parameter is bound to a different clip value, its render read is evaluated against the new binding rather
// than reusing the value evaluated against the old one.
TEST(AutoParamTests, RenderReadFollowsANewBinding) {
	addCurve();
	param.grabValueFromPos(8, 32);
	CHECK_EQUAL(145, param.getValueForRender());
	ClipParamValue other;
	other.bindPreset(&preset);
	other.setValue(200);
	param.bindClipValue(&other);
	// Nodes keep their absolute values when the binding changes.
	CHECK_EQUAL(param.getValueForClip(other.getValue()), param.getValueForRender());
	param.bindClipValue(&clip);
}

// A cloned curve doesn't carry over its source's evaluated value: a copy bound to a different clip value renders its
// own value and the source keeps its own, where a reused evaluation would render the copy at the source's value.
TEST(AutoParamTests, CloneDoesNotReuseTheSourceEvaluation) {
	addCurve();
	param.grabValueFromPos(8, 32);
	CHECK_EQUAL(145, param.getValueForRender());
	LazyParamNodeVector curve;
	CHECK(curve.cloneFrom(&param.editNodes()));
	CHECK_FALSE(curve.get()->value.isCurrent());
	curve.empty();
	ClipParamValue other_clip;
	other_clip.bindPreset(&preset);
	other_clip.setValue(150);
	AutoParamData copy;
	copy.bindClipValue(&other_clip);
	copy.cloneFrom(&param, true);
	CHECK_EQUAL(copy.getValueForClip(other_clip.getValue()), copy.getValueForRender());
	CHECK_EQUAL(145, param.getValueForRender());
	copy.deleteAutomationBasicForSetup();
}

// Undoing a curve change keeps the live interpolation increment, its remainder and the override time, which belong to
// playback rather than to the curve, so an undo during playback doesn't make a ramp jump or cancel an override.
TEST(AutoParamTests, UndoKeepsLiveInterpolationAndOverrideContext) {
	AutoParamState state;
	CHECK_EQUAL(0, param.setNodeAtPos(0, 100, false));
	param.captureState(state, false);
	param.editNodes().get()->valueIncrementPerHalfTick = 123;
	param.editNodes().get()->interpolation_increment_remainder_float_ = 0.25f;
	param.editNodes().get()->renewedOverridingAtTime = 456;
	param.swapStateBasicForSetup(&state);
	CHECK_EQUAL(123, param.editNodes().get()->valueIncrementPerHalfTick);
	DOUBLES_EQUAL(0.25, param.editNodes().get()->interpolation_increment_remainder_float_, 0);
	CHECK_EQUAL(456, param.editNodes().get()->renewedOverridingAtTime);
	state.nodes.empty();
}

// Removing a parameter's clip value binding makes it standalone, starting at zero, and rebases its nodes so they keep
// their absolute values; the standalone value then holds any 32-bit value.
TEST(AutoParamTests, ClearingBindingActivatesStandaloneValueAndRebasesNodes) {
	addCurve();
	param.bindClipValue(nullptr);
	CHECK_EQUAL(0, param.getCurrentValue());
	CHECK_EQUAL(135, param.getValueAtPos(0, 32));
	param.setCurrentValueBasicForSetup(INT32_MIN);
	CHECK_EQUAL(INT32_MIN, param.getCurrentValue());
}

// Trimming a curve to its first nodes (AutoParamData::copyNodesForTrim()) leaves the original intact for the undo
// record and keeps the nodes' offsets and interpolation, the current value and the live playback state. Undo and redo
// then swap between the full and trimmed curves, so shortening a clip during playback neither jumps its value nor loses
// the nodes cut.
TEST(AutoParamTests, UndoableTrimPreservesPlaybackStateAndSupportsUndoRedo) {
	addCurve();
	CHECK(param.setNodeAtPos(32, 175, true) >= 0);
	CHECK(param.grabValueFromPos(8, 48));
	param.editNodes().get()->valueIncrementPerHalfTick = 123;
	param.editNodes().get()->interpolation_increment_remainder_float_ = 0.25f;
	param.editNodes().get()->renewedOverridingAtTime = 456;

	AutoParamState before;
	LazyParamNodeVector trimmed;
	CHECK(param.copyNodesForTrim(2, trimmed) == Error::NONE);
	// Preparing the replacement must leave the original intact for the undo snapshot.
	CHECK_EQUAL(3, param.editNodes().getNumElements());
	CHECK_EQUAL(145, param.getCurrentValue());
	param.captureState(before, true);
	param.editNodes().swapStateWith(&trimmed);

	CHECK_EQUAL(2, param.editNodes().getNumElements());
	CHECK_EQUAL(0, param.editNodes().getElement(0)->pos);
	CHECK_EQUAL(16, param.editNodes().getElement(1)->pos);
	CHECK_EQUAL(10, param.editNodes().getElement(0)->offset);
	CHECK_EQUAL(30, param.editNodes().getElement(1)->offset);
	CHECK(param.editNodes().getElement(1)->interpolated);
	CHECK_EQUAL(125, param.getClipValue());
	CHECK_EQUAL(20, param.getAutomationOffset());
	CHECK_EQUAL(145, param.getCurrentValue());
	CHECK_EQUAL(123, param.editNodes().get()->valueIncrementPerHalfTick);
	DOUBLES_EQUAL(0.25, param.editNodes().get()->interpolation_increment_remainder_float_, 0);
	CHECK_EQUAL(456, param.editNodes().get()->renewedOverridingAtTime);

	param.swapStateBasicForSetup(&before);
	CHECK_EQUAL(3, param.editNodes().getNumElements());
	CHECK_EQUAL(175, param.getNodeValue(param.editNodes().getElement(2)));
	CHECK_EQUAL(145, param.getCurrentValue());
	param.swapStateBasicForSetup(&before);
	CHECK_EQUAL(2, param.editNodes().getNumElements());
	CHECK_EQUAL(145, param.getCurrentValue());
	CHECK_EQUAL(123, param.editNodes().get()->valueIncrementPerHalfTick);
	CHECK_EQUAL(456, param.editNodes().get()->renewedOverridingAtTime);
}

// A trimmed curve keeps the float interpolation increment and its remainder, the override time, and its offset from the
// clip value, so it goes on interpolating smoothly and following a baseline change afterwards.
TEST(AutoParamTests, UndoableTrimPreservesFloatInterpolationAndRelativeOffset) {
	addCurve();
	CHECK(param.setNodeAtPos(32, 175, true) >= 0);
	CHECK(param.grabValueFromPos(8, 48));
	param.editNodes().get()->value_increment_per_half_tick_float = 1.5f;
	param.editNodes().get()->interpolation_increment_remainder_float_ = 0.75f;
	param.editNodes().get()->renewedOverridingAtTime = 789;
	LazyParamNodeVector trimmed;
	CHECK(param.copyNodesForTrim(2, trimmed) == Error::NONE);
	param.editNodes().swapStateWith(&trimmed);
	CHECK_EQUAL(145, param.getCurrentValue());
	DOUBLES_EQUAL(1.5, param.editNodes().get()->value_increment_per_half_tick_float, 0);
	DOUBLES_EQUAL(0.75, param.editNodes().get()->interpolation_increment_remainder_float_, 0);
	CHECK_EQUAL(789, param.editNodes().get()->renewedOverridingAtTime);
	preset += 10;
	CHECK_EQUAL(155, param.getCurrentValue());
	CHECK_EQUAL(20, param.getAutomationOffset());
}

// Undo restores a clip value's whole offset even when a linked baseline change has pushed the value past the 32-bit
// range, in either direction, so when the baseline returns the clip value is where it was rather than clamped.
TEST(AutoParamTests, UndoPreservesScalarOvershootAfterLinkedBaselineChange) {
	for (int direction : {-1, 1}) {
		preset = 0;
		clip.setValue(direction * 100);
		preset = direction > 0 ? INT32_MAX : INT32_MIN;
		AutoParamState state;
		param.captureState(state, false);
		clip.setValue(0);
		param.swapStateBasicForSetup(&state);
		CHECK_EQUAL(direction * 100, clip.getOffset());
		preset = 0;
		CHECK_EQUAL(direction * 100, param.getCurrentValue());
		param.swapStateBasicForSetup(&state);
		param.swapStateBasicForSetup(&state);
		CHECK_EQUAL(direction * 100, param.getCurrentValue());
	}
}

// When a full preset's zero-baseline patch cable slot is handed to another route, a clip detached from it first keeps
// its clip value and automation, and other routes' baselines are untouched, however often the slot is reused and
// without the table growing; otherwise the new route's baseline would move the old route's values.
TEST(AutoParamTests, ReusingZeroPresetRouteDoesNotChangeDetachedAutomation) {
	PatchCablePresetValues values;
	values.count = kMaxNumPatchCables;
	for (int i = 0; i < values.count; ++i)
		values.entries[i] = {static_cast<uint32_t>(i), i + 1};
	values.entries[0].value = 0;
	clip.bindPreset(values.find(0));
	clip.setValue(25);
	addCurve();
	const int32_t* surviving = values.find(1);
	for (uint32_t id = 100; id < 200; ++id) {
		clip.detachZeroPreset();
		auto* slot = values.reuseZeroEntry(id);
		CHECK(slot);
		*slot = 200;
		CHECK_EQUAL(25, param.getClipValue());
		CHECK_EQUAL(135, param.getValueAtPos(0, 32));
		CHECK_EQUAL(2, *surviving);
		*slot = 0;
	}
	CHECK_EQUAL(kMaxNumPatchCables, values.count);
}

// Detaching from a zero-baseline slot about to be reused (ClipParamValue::detachFromPreset()) affects only values bound
// to that slot: another route with a zero baseline stays bound to its own and follows it, e.g. when a later preset save
// sets it.
TEST(AutoParamTests, ReusingAZeroPresetSlotLeavesOtherZeroRoutesBound) {
	PatchCablePresetValues values;
	values.count = kMaxNumPatchCables;
	for (int i = 0; i < values.count; ++i) {
		values.entries[i] = {static_cast<uint32_t>(i), i + 1};
	}
	values.entries[0].value = 0;
	values.entries[1].value = 0;
	ClipParamValue reused;
	ClipParamValue unrelated;
	reused.bindPreset(values.find(0));
	unrelated.bindPreset(values.find(1));
	const int32_t* slot = values.zeroEntry();
	CHECK(slot == values.find(0));
	reused.detachFromPreset(slot);
	unrelated.detachFromPreset(slot);
	auto* storage = values.reuseZeroEntry(100);
	CHECK(storage == slot);
	*storage = 300;
	CHECK_EQUAL(0, reused.getValue());
	// The other zero route still follows its own baseline, e.g. one a later preset save sets.
	values.entries[1].value = 40;
	CHECK_EQUAL(40, unrelated.getValue());
}

// Undo restores an automated parameter's whole clip offset past a saturated baseline, along with its nodes' relative
// offsets, so its curve returns to where it was when the baseline does.
TEST(AutoParamTests, UndoPreservesAutomatedScalarOvershootAndRelativeNodes) {
	preset = 0;
	clip.setValue(100);
	CHECK(param.setNodeAtPos(0, 110, false) >= 0);
	param.setCurrentValueBasicForSetup(110);
	preset = INT32_MAX;
	AutoParamState state;
	param.captureState(state, false);
	clip.setValue(0);
	param.swapStateBasicForSetup(&state);
	CHECK_EQUAL(100, clip.getOffset());
	CHECK_EQUAL(10, param.editNodes().getElement(0)->offset);
	preset = 0;
	CHECK_EQUAL(110, param.getCurrentValue());
	param.swapStateBasicForSetup(&state);
	param.swapStateBasicForSetup(&state);
	CHECK_EQUAL(110, param.getCurrentValue());
}

// The layered parameter string keeps a clip value past the 32-bit range and each node's offset and interpolation
// exactly, so a saved song reloads with its automation where it was once the baseline returns. Before playback, the
// loaded value is the curve's at the loop start, not at the position playback had reached when saved.
TEST(AutoParamTests, LayeredStringRoundTripsSaturatedCurveAndScalar) {
	clip.setValue(INT32_MAX - 100);
	CHECK(param.setNodeAtPos(0, INT32_MAX, false) >= 0);
	CHECK(param.setNodeAtPos(16, INT32_MAX - 50, true) >= 0);
	preset += 1000;
	param.grabValueFromPos(8, 32);
	int64_t scalar = param.getUnclampedClipValue();
	MemorySerializer written;
	param.writeLayeredToFile(written);
	param.deleteAutomationBasicForSetup();
	clip.setValue(0);
	MemoryDeserializer reader;
	reader.bytes = written.bytes;
	CHECK(param.readLayeredFromFile(reader, 32) == Error::NONE);
	CHECK_EQUAL(scalar, param.getUnclampedClipValue());
	CHECK_EQUAL(2, param.editNodes().getNumElements());
	CHECK_EQUAL(100, param.editNodes().getElement(0)->offset);
	CHECK_FALSE(param.editNodes().getElement(0)->interpolated);
	CHECK_EQUAL(50, param.editNodes().getElement(1)->offset);
	CHECK(param.editNodes().getElement(1)->interpolated);
	// The value before playback is the curve's at the loop start, not at the position saved.
	CHECK_EQUAL(100, param.getAutomationOffset());
	preset -= 1000;
	CHECK_EQUAL(INT32_MAX - 100, param.getClipValue());
	CHECK_EQUAL(INT32_MAX - 50, param.getValueAtPos(16, 32));
}

// The layered string writes each value as 8 hex digits, using the wide form of 'w' and 16 digits only for one past the
// 32-bit range, keeping song files compact while still holding such values.
TEST(AutoParamTests, LayeredStringUsesNarrowValuesUnlessTheyOverflow) {
	CHECK(param.setNodeAtPos(16, 135, true) >= 0);
	MemorySerializer narrow;
	param.writeLayeredToFile(narrow);
	STRCMP_EQUAL("1:0000007D800000100000000A", narrow.bytes.c_str());
	clip.setUnclampedValue(int64_t{INT32_MAX} + 1);
	MemorySerializer wide;
	param.writeLayeredToFile(wide);
	STRCMP_EQUAL("1:w0000000080000000800000100000000A", wide.bytes.c_str());
}

// A curve's nodes are read into room reserved for all the string still holds, as the legacy reader does, rather than
// growing the curve as each is read.
TEST(AutoParamTests, LayeredStringReservesRoomForItsNodesAtOnce) {
	constexpr int32_t kNodes = 200;
	for (int32_t i = 0; i < kNodes; ++i) {
		CHECK(param.setNodeAtPos(i, 135 + i, (i % 2) != 0) >= 0);
	}
	MemorySerializer written;
	param.writeLayeredToFile(written);
	param.deleteAutomationBasicForSetup();
	MemoryDeserializer reader;
	reader.bytes = written.bytes;
	const size_t before = parameter_test::allocationAttempts();
	CHECK(param.readLayeredFromFile(reader, kNodes) == Error::NONE);
	// The curve and its nodes.
	LONGS_EQUAL(2, parameter_test::allocationAttempts() - before);
	LONGS_EQUAL(kNodes, param.editNodes().getNumElements());
	LONGS_EQUAL(135 + kNodes - 1, param.getValueAtPos(kNodes - 1, kNodes));
}

// The room reserved is for the shortest encoding of a node. A curve of wide offsets, 25 characters a node, has fewer
// nodes than that, and gives the rest back: it would otherwise keep half as much again as its nodes use.
TEST(AutoParamTests, LayeredStringOfWideOffsetsKeepsOnlyItsNodes) {
	constexpr int32_t kNodes = 200;
	clip.setValue(INT32_MAX);
	for (int32_t i = 0; i < kNodes; ++i) {
		CHECK(param.setNodeAtPos(i, INT32_MIN + i, false) >= 0);
	}
	MemorySerializer written;
	param.writeLayeredToFile(written);
	LONGS_EQUAL(10 + 25 * kNodes, written.bytes.size());
	MemoryDeserializer reader;
	reader.bytes = written.bytes;
	CHECK(param.readLayeredFromFile(reader, kNodes) == Error::NONE);
	LONGS_EQUAL(kNodes, param.nodeCount());
	LONGS_EQUAL(INT32_MIN + kNodes - 1, param.getValueAtPos(kNodes - 1, kNodes));
	// Growth keeps a few spare nodes; the reservation was for 113 more.
	const auto bytes = GeneralMemoryAllocator::get().getAllocatedSize(param.editNodes().getElement(0));
	CHECK_TEXT(bytes <= (kNodes + 16) * sizeof(ParamNode),
	           StringFromFormat("%d nodes keep %u bytes", kNodes, static_cast<unsigned>(bytes)).asCharString());
}

// A curve read up to a limit gives back the room reserved for the nodes past it.
TEST(AutoParamTests, LayeredStringCutShortKeepsOnlyTheNodesItRead) {
	constexpr int32_t kNodes = 200;
	for (int32_t i = 0; i < kNodes; ++i) {
		CHECK(param.setNodeAtPos(i, i + 100, false) >= 0);
	}
	MemorySerializer written;
	param.writeLayeredToFile(written);
	MemoryDeserializer reader;
	reader.bytes = written.bytes;
	CHECK(param.readLayeredFromFile(reader, 1) == Error::NONE);
	LONGS_EQUAL(1, param.nodeCount());
	LONGS_EQUAL(100, param.getValueAtPos(0, 1));
	const auto bytes = GeneralMemoryAllocator::get().getAllocatedSize(param.editNodes().getElement(0));
	CHECK_TEXT(bytes <= 16 * sizeof(ParamNode),
	           StringFromFormat("One node keeps %u bytes", static_cast<unsigned>(bytes)).asCharString());
}

// Reading the layered string drops nodes at or past the read limit, e.g. beyond the clip's length, while the clip value
// and the nodes before it keep their values, even near the bottom of the range.
TEST(AutoParamTests, LayeredStringDropsNodesPastTheReadLimit) {
	clip.setValue(INT32_MIN + 100);
	CHECK(param.setNodeAtPos(0, INT32_MIN, false) >= 0);
	CHECK(param.setNodeAtPos(16, INT32_MIN + 50, true) >= 0);
	preset -= 1000;
	MemorySerializer written;
	param.writeLayeredToFile(written);
	MemoryDeserializer reader;
	reader.bytes = written.bytes;
	CHECK(param.readLayeredFromFile(reader, 8) == Error::NONE);
	CHECK_EQUAL(1, param.editNodes().getNumElements());
	CHECK_EQUAL(-100, param.editNodes().getElement(0)->offset);
	preset += 1000;
	CHECK_EQUAL(INT32_MIN + 100, param.getClipValue());
	CHECK_EQUAL(INT32_MIN, param.getValueAtPos(0, 8));
}

// Cloning a parameter keeps all of a clip value past the 32-bit range rather than its clamped value, so a copied clip
// holds exactly its source's value, including the part hidden by saturation.
TEST(AutoParamTests, CloningPreservesUnclampedScalar) {
	clip.setUnclampedValue(int64_t{INT32_MAX} + 1000);
	ClipParamValue destination;
	AutoParamData cloned;
	cloned.bindClipValue(&destination);
	cloned.cloneFrom(&param, true);
	CHECK_EQUAL(param.getUnclampedClipValue(), cloned.getUnclampedClipValue());
	cloned.deleteAutomationBasicForSetup();
}

// Tempo automation which goes to zero or below gives the clock a minimum tempo (deluge::tempo::clockValue()) rather
// than stopping it, while the curve keeps its offsets, so raising the clip value again restores the tempo the curve
// had.
TEST(AutoParamTests, TempoClockClampsNegativeCurveWithoutDestroyingOffsets) {
	clip.setValue(10000);
	CHECK(param.setNodeAtPos(0, 10000, false) >= 0);
	CHECK(param.setNodeAtPos(16, 8000, true) >= 0);
	clip.setValue(1000);
	CHECK_EQUAL(1000, deluge::tempo::clockValue(param.getValueAtPos(0, 32)));
	CHECK_EQUAL(1, deluge::tempo::clockValue(param.getValueAtPos(16, 32)));
	CHECK_EQUAL(1, deluge::tempo::clockValue(0));
	CHECK_EQUAL(1, deluge::tempo::clockValue(INT32_MIN));
	clip.setValue(10000);
	CHECK_EQUAL(8000, deluge::tempo::clockValue(param.getValueAtPos(16, 32)));
	CHECK_EQUAL(-2000, param.editNodes().getElement(1)->offset);
}

// Saving a preset makes the saved value the new baseline, and each clip bound to it is first rebased
// (ClipParamValue::preserveBeforePresetChange()) so its clip value, curve and any value past the range stay as they
// were, while values bound to other baselines are untouched. A clip then set to the baseline is at the saved value.
TEST(AutoParamTests, SavingPresetRebasesClipsWithoutChangingScalarOrCurve) {
	addCurve();
	param.grabValueFromPos(8, 32);
	ClipParamValue saturated;
	saturated.bindPreset(&preset);
	saturated.setUnclampedValue(int64_t{INT32_MAX} + 500);
	int32_t unrelatedPreset = 50;
	ClipParamValue unrelated;
	unrelated.bindPreset(&unrelatedPreset);
	unrelated.setValue(60);
	int32_t saved = param.getCurrentValue();
	clip.preserveBeforePresetChange(&preset, saved);
	saturated.preserveBeforePresetChange(&preset, saved);
	unrelated.preserveBeforePresetChange(&preset, saved);
	preset = saved;
	CHECK_EQUAL(145, preset);
	CHECK_EQUAL(125, clip.getValue());
	CHECK_EQUAL(145, param.getCurrentValue());
	CHECK_EQUAL(10, param.editNodes().getElement(0)->offset);
	CHECK_EQUAL(int64_t{INT32_MAX} + 500, saturated.getUnclampedValue());
	CHECK_EQUAL(60, unrelated.getValue());
	clip.setValue(preset);
	CHECK_EQUAL(145, param.getClipValue());
	CHECK_EQUAL(165, param.getCurrentValue());
}

// A tempo undo record (deluge::tempo::Change) restores the clip value and timer period together, coalesced encoder
// turns replacing only the state after, and undo and redo leave the tempo curve's offsets alone, so the automated tempo
// follows the restored value.
TEST(AutoParamTests, TempoUndoAndRedoRestoreCoalescedScalarAndClockWithoutChangingCurve) {
	clip.setValue(12000);
	CHECK(param.setNodeAtPos(0, 15000, false) >= 0);
	CHECK(param.grabValueFromPos(0, 32));
	deluge::tempo::Change change(735, 730, clip.getUnclampedValue(), 12100);
	clip.setValue(12100);
	change.updateAfter(725, 12200);
	clip.setValue(12200);
	CHECK_EQUAL(15200, param.getCurrentValue());
	CHECK_EQUAL(735, change.restore(false, clip));
	CHECK_EQUAL(12000, clip.getValue());
	CHECK_EQUAL(15000, param.getCurrentValue());
	CHECK_EQUAL(725, change.restore(true, clip));
	CHECK_EQUAL(12200, clip.getValue());
	CHECK_EQUAL(15200, param.getCurrentValue());
	CHECK_EQUAL(3000, param.editNodes().getElement(0)->offset);
}

// With a read limit of zero, as when automation isn't to be read, the layered string gives only the clip value and the
// parameter is left without automation.
TEST(AutoParamTests, LayeredStringReadsNoNodesWhenAutomationIsNotRead) {
	addCurve();
	MemorySerializer written;
	param.writeLayeredToFile(written);
	MemoryDeserializer reader;
	reader.bytes = written.bytes;
	CHECK(param.readLayeredFromFile(reader, 0) == Error::NONE);
	CHECK_EQUAL(125, param.getClipValue());
	CHECK_FALSE(param.isAutomated());
}

// The layered string's hex digits read in either case, as the format allows, and a character which isn't one is
// corrupt, leaving the parameter as it was, rather than read as some other value.
TEST(AutoParamTests, LayeredStringsReadHexDigitsInEitherCase) {
	MemoryDeserializer input;
	input.bytes = "1:0000000f";
	CHECK(param.readLayeredFromFile(input, 32) == Error::NONE);
	LONGS_EQUAL(15, param.getClipValue());
	MemoryDeserializer corrupt;
	corrupt.bytes = "1:0000000g";
	CHECK(param.readLayeredFromFile(corrupt, 32) == Error::FILE_UNSUPPORTED);
	LONGS_EQUAL(15, param.getClipValue());
}

// A truncated, later-version, legacy-format or otherwise malformed layered string is rejected as unsupported and leaves
// the parameter's clip value and curve as they were, rather than loading part of it.
TEST(AutoParamTests, MalformedLayeredStringDoesNotChangeLoadedValue) {
	addCurve();
	for (char const* bytes : {"1:0000", "2:0000007D", "0x0000007D", "1:w00000000"}) {
		MemoryDeserializer reader;
		reader.bytes = bytes;
		CHECK(param.readLayeredFromFile(reader, 32) == Error::FILE_UNSUPPORTED);
		CHECK_EQUAL(125, param.getClipValue());
		CHECK_EQUAL(2, param.editNodes().getNumElements());
	}
}

// A preset save writes, and records (PresetSaveValues), a parameter's clip value under its automation, not where the
// curve is playing, so the save gives the same value wherever playback is, and writing leaves the baseline alone;
// otherwise the new baseline would differ from the preset saved.
TEST(AutoParamTests, PresetSaveWritesTheClipValueUnderTheAutomation) {
	addCurve();
	param.grabValueFromPos(0, 32);
	CHECK_EQUAL(135, param.getCurrentValue());
	PresetSaveValues saved;
	MemorySerializer writer;
	// Collection writers record the value they serialized under their own ID.
	PresetSaveValues::record(nullptr, 7, param.writeToFile(writer, false));
	param.grabValueFromPos(16, 32);
	CHECK_EQUAL(155, param.getCurrentValue());
	CHECK(saved.error() == Error::NONE);
	CHECK(saved.find(nullptr, 7).has_value());
	CHECK_EQUAL(125, *saved.find(nullptr, 7));
	STRCMP_EQUAL("0x0000007D", writer.bytes.c_str());
	CHECK_EQUAL(100, preset);
}

// Writing a parameter with its automation, as a song save does, records nothing for a preset save and leaves the
// baseline alone, so saving a song can't change a preset's value.
TEST(AutoParamTests, SavingSongDoesNotCaptureOrChangePresetBaseline) {
	addCurve();
	PresetSaveValues saved;
	MemorySerializer writer;
	// Only collection writers record, and only when not writing automation.
	param.writeToFile(writer, true);
	CHECK_FALSE(saved.find(nullptr, 0).has_value());
	CHECK_EQUAL(100, preset);
}

// A layered string read into a temporary parameter, as a patch cable is loaded, then cloned into the clip's own
// parameter keeps its clip value past the 32-bit range and its node offsets, so the cable's automation follows the
// baseline as it did when saved.
TEST(BoundParamDataTests, LayeredStringSurvivesCableLoadAndClone) {
	original.clipValue.setUnclampedValue(int64_t{INT32_MAX} + 1000);
	CHECK(original.param.setNodeAtPos(0, INT32_MAX - 30, false) >= 0);
	MemorySerializer written;
	original.param.writeLayeredToFile(written);
	ClipParamValue temporary_scalar;
	AutoParamData temporary;
	temporary.bindClipValue(&temporary_scalar);
	MemoryDeserializer reader;
	reader.bytes = written.bytes;
	CHECK(temporary.readLayeredFromFile(reader, 32) == Error::NONE);
	copy.param.cloneFrom(&temporary, true);
	temporary.deleteAutomationBasicForSetup();
	CHECK_EQUAL(int64_t{INT32_MAX} + 1000, copy.clipValue.getUnclampedValue());
	CHECK_EQUAL(-30, copy.param.editNodes().getElement(0)->offset);
	preset -= 2000;
	CHECK_EQUAL(INT32_MAX - 1030, copy.param.getValueAtPos(0, 32));
}

// The preset save record keeps each parameter's value under its collection and ID, for many parameters of several
// collections recorded in any order, and the last value written for a parameter is the one kept.
TEST(AutoParamTests, PresetSaveSnapshotIndexesMultipleParametersAndKeepsLastWrittenValue) {
	// Only the identity of a collection is used; it is never dereferenced.
	std::array<int32_t, 2> owners{};
	// NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
	const auto* first = reinterpret_cast<const ParamCollection*>(&owners[0]);
	// NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
	const auto* second = reinterpret_cast<const ParamCollection*>(&owners[1]);
	PresetSaveValues saved;
	for (int32_t i = 63; i >= 0; --i) {
		PresetSaveValues::record(first, i, i * 10);
		PresetSaveValues::record(second, i, i * -10);
	}
	PresetSaveValues::record(first, 31, -123);
	CHECK(saved.error() == Error::NONE);
	for (int32_t i = 0; i < 64; ++i) {
		CHECK(saved.find(first, i).has_value());
		CHECK_EQUAL(i == 31 ? -123 : i * 10, *saved.find(first, i));
		CHECK_EQUAL(i * -10, *saved.find(second, i));
	}
	CHECK_FALSE(saved.find(first, 64).has_value());
}

// The layered string holds a clip value and node offset far beyond any difference of two 32-bit values, as rebased
// curves can reach, so they reload exactly rather than clamped.
TEST(AutoParamTests, LayeredStringRetainsValuesBeyondEndpointDifferences) {
	constexpr int64_t wide = int64_t{1} << 40;
	clip.setUnclampedValue(wide);
	CHECK(param.setNodeAtPos(0, 100, false) >= 0);
	param.editNodes().getElement(0)->offset = -wide;
	MemorySerializer written;
	param.writeLayeredToFile(written);
	param.deleteAutomationBasicForSetup();
	clip.setValue(0);
	MemoryDeserializer reader;
	reader.bytes = written.bytes;
	CHECK(param.readLayeredFromFile(reader, 32) == Error::NONE);
	CHECK_EQUAL(wide, param.getUnclampedClipValue());
	CHECK_EQUAL(-wide, param.editNodes().getElement(0)->offset);
}

// A node's packed offset (ParamNodeOffset) stores every value in its range exactly, including 33-bit differences, and
// saturates at its limits rather than wrapping, so an extreme offset can't become one of the opposite sign.
TEST(AutoParamTests, PackedNodeOffsetsRoundTripAndSaturate) {
	ParamNode node;
	for (int64_t value : {int64_t{0}, int64_t{-1}, int64_t{INT32_MIN} - INT32_MAX, int64_t{UINT32_MAX} + 1,
	                      ParamNodeOffset::kMin, ParamNodeOffset::kMax}) {
		node.offset = value;
		CHECK_EQUAL(value, static_cast<int64_t>(node.offset));
	}
	node.offset = INT64_MAX;
	CHECK_EQUAL(ParamNodeOffset::kMax, static_cast<int64_t>(node.offset));
	node.offset = INT64_MIN;
	CHECK_EQUAL(ParamNodeOffset::kMin, static_cast<int64_t>(node.offset));
	node.offset = ParamNodeOffset::kMax - 1;
	node.offset += 5;
	CHECK_EQUAL(ParamNodeOffset::kMax, static_cast<int64_t>(node.offset));
}

// A node offset in the layered string beyond what node storage holds ends the read of the curve there, keeping the clip
// value read before it, rather than storing a wrapped or saturated node.
TEST(AutoParamTests, LayeredStringStopsAtOffsetsBeyondNodeStorage) {
	CHECK(param.setNodeAtPos(0, 100, false) >= 0);
	MemorySerializer written;
	param.writeLayeredToFile(written);
	// Replace the node's 8-digit offset with a value node storage cannot hold.
	written.bytes.replace(written.bytes.size() - 8, 8, "w0100000000000000");
	MemoryDeserializer reader;
	reader.bytes = written.bytes;
	CHECK(param.readLayeredFromFile(reader, 32) == Error::NONE);
	CHECK_EQUAL(125, param.getClipValue());
	CHECK_FALSE(param.isAutomated());
}

// Setting a loaded song's effective tempo from its saved timer (Song::setBPM() without recording) moves only the
// automation's current offset, leaving the baseline, clip value and nodes as saved; deleting the automation then
// returns to the saved clip value.
TEST(AutoParamTests, ReconcilingLoadedTempoDoesNotShiftSavedScalarOrNodes) {
	preset = 12000;
	clip.setValue(12000);
	CHECK(param.setNodeAtPos(0, 15000, false) >= 0);
	CHECK(param.grabValueFromPos(0, 96));
	// Song::setBPM(..., false) reaches this production operation through setCurrentValueWithNoReversionOrRecording.
	// Reconcile the effective BPM from the saved timer, rather than editing its clip scalar.
	param.setCurrentValueBasicForSetup(14000);
	CHECK_EQUAL(12000, preset);
	CHECK_EQUAL(12000, clip.getValue());
	CHECK_EQUAL(14000, param.getCurrentValue());
	CHECK_EQUAL(2000, param.getAutomationOffset());
	CHECK_EQUAL(3000, param.editNodes().getElement(0)->offset);
	param.deleteAutomationBasicForSetup();
	CHECK_EQUAL(12000, param.getCurrentValue());
}

// When a preset save rebases a baseline which a linked undo record would restore below the 32-bit range, the part the
// baseline can't hold is kept as a shift of the bound clips' offsets, so undo and redo still return each clip to its
// value. Values bound to other baselines aren't shifted.
TEST(AutoParamTests, LinkedUndoKeepsWhatARebasedBaselineCannotHoldAsAnOffsetShift) {
	// A linked edit moved the baseline from its minimum to its maximum; undo restores the minimum.
	preset = INT32_MAX;
	clip.setValue(INT32_MAX);
	int32_t undo_value = INT32_MIN;
	int64_t undo_shift = 0;
	// A clip saved near the minimum becomes the baseline, so the undo target moves below int32.
	int32_t saved = INT32_MIN + 10;
	int64_t target = int64_t{undo_value} + undo_shift + (int64_t{saved} - preset);
	clip.preserveBeforePresetChange(&preset, saved);
	preset = saved;
	undo_value = ClipParamValue::resolve(target);
	undo_shift = target - undo_value;
	CHECK_EQUAL(INT32_MAX, clip.getValue());
	CHECK_EQUAL(INT32_MIN, undo_value);
	CHECK(undo_shift < 0);

	// Undo, then redo with the record it leaves.
	int32_t redo_value = preset;
	clip.shiftOffset(&preset, undo_shift);
	preset = undo_value;
	CHECK_EQUAL(INT32_MIN, clip.getValue());
	clip.shiftOffset(&preset, -undo_shift);
	preset = redo_value;
	CHECK_EQUAL(INT32_MAX, clip.getValue());

	int32_t other_preset = 0;
	ClipParamValue other;
	other.bindPreset(&other_preset);
	other.setValue(5);
	other.shiftOffset(&preset, undo_shift);
	CHECK_EQUAL(5, other.getValue());
}
