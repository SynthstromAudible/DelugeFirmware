#include "CppUTest/TestHarness.h"
#include "mocks/attribute_io.h"
#include "modulation/automation/auto_param.h"
#include "modulation/params/param_control_value.h"
#include "modulation/params/param_manager.h"
#include "modulation/params/param_node.h"
#include "modulation/params/param_set.h"
#include "modulation/patch/patch_cable.h"
#include "storage/preset_save_values.h"
#include <type_traits>
#include <utility>

using namespace deluge::modulation::params;

template <typename T>
concept HasPublicScalarRestore = requires(T& param) { param.restoreClipValue(0); };
template <typename T>
concept HasPublicCurveRepresentation = requires(T& param) { param.getCurveValue(); };
template <typename T>
concept HasPublicNodeBase = requires(T& param) { param.getNodeBase(); };
static_assert(!HasPublicScalarRestore<AutoParam>);
static_assert(!HasPublicCurveRepresentation<AutoParam>);
static_assert(!HasPublicNodeBase<AutoParam>);

// Ordinary callers cannot recover mutable live storage.
static_assert(!std::is_convertible_v<AutoParam*, AutoParamData*>);
static_assert(std::is_same_v<decltype(std::declval<AutoParam&>().data()), const AutoParamData&>);
template <typename T>
concept HasMutableNodes = requires(T& param) { param.editNodes(); };
static_assert(!HasMutableNodes<AutoParam>);
static_assert(std::is_same_v<decltype(std::declval<AutoParam&>().nodeAt(0)), const ParamNode*>);
static_assert(!HasMutableNodes<const AutoParamData>);

// Ordinary fixed-parameter consumers must choose the render or control reader.
// The unsummarized fallback remains available only inside the owning containers.
template <typename T>
concept HasPublicUnsummarizedRead = requires(const T& params) { params.getValue(0); };
static_assert(!HasPublicUnsummarizedRead<ParamSet>);
static_assert(!HasPublicUnsummarizedRead<PatchedParamSet>);
static_assert(!HasPublicUnsummarizedRead<UnpatchedParamSet>);
static_assert(!HasPublicUnsummarizedRead<ExpressionParamSet>);
template <typename T>
concept HasPublicRenderRead =
    requires(const T& params, const ParamCollectionSummary& summary) { params.getValueForRender(0, summary); };
static_assert(!HasPublicRenderRead<ParamSet>);
static_assert(!HasPublicRenderRead<PatchedParamSet>);
static_assert(!HasPublicRenderRead<UnpatchedParamSet>);
static_assert(std::is_same_v<decltype(std::declval<ParamManager&>().patchedRenderValues()), ParamRenderValues>);
static_assert(std::is_same_v<decltype(std::declval<ParamManager&>().unpatchedRenderValues()), ParamRenderValues>);
static_assert(!std::is_constructible_v<ParamRenderValues, const ParamCollectionSummary&>);
static_assert(!std::is_default_constructible_v<ParamRenderValues>);
static_assert(std::is_same_v<decltype(std::declval<const ParamRenderValues&>().get(0)), int32_t>);
// The reader is brought up to date when made, then is just the resolved values.
#ifndef PARAMETER_RESOLVED_VERIFY
static_assert(sizeof(ParamRenderValues) == sizeof(void*));
#endif
static_assert(requires(const ExpressionParamSet& params) { params.getExpressionValue(0); });

TEST_GROUP(ParameterControlValueTests) {
	int32_t preset = 100;
	ClipParamValue scalar;
	AutoParamData automation;

	void setup() override {
		scalar.bindPreset(&preset);
		scalar.setValue(125);
		automation.bindClipValue(&scalar);
	}
	void teardown() override {
		automation.deleteAutomationBasicForSetup();
	}

	void addCurve() {
		CHECK(automation.setNodeAtPos(0, 135, false) >= 0);
		CHECK(automation.setNodeAtPos(16, 155, true) >= 0);
		CHECK(automation.grabValueFromPos(8, 32));
	}
};

// A control of an unautomated parameter of any kind reads the shared baseline under Track Link and the clip value
// otherwise, without automation to read from, and the read allocates no curve storage.
TEST(ParameterControlValueTests, ScalarReadsDoNotRequireAutomationOrAllocateCurveStorage) {
	for (Kind kind : {Kind::PATCHED, Kind::UNPATCHED_SOUND, Kind::UNPATCHED_GLOBAL, Kind::MIDI, Kind::PATCH_CABLE}) {
		CHECK_EQUAL(100, readControlValue(controlLayer(kind, true, true, true), &scalar, nullptr));
		CHECK_EQUAL(125, readControlValue(controlLayer(kind, true, true, false), &scalar, nullptr));
	}
	POINTERS_EQUAL(nullptr, automation.editNodes().get());
}

// A control editing a layer reads that layer, baseline or clip value, even when the parameter is automated, and one
// which doesn't edit a layer, or an expression parameter, reads the curve's live value; reading the wrong layer would
// make a knob jump on its first turn.
TEST(ParameterControlValueTests, AutomatedControlReadsChoosePresetClipOrLiveValue) {
	addCurve();
	for (Kind kind : {Kind::PATCHED, Kind::UNPATCHED_SOUND, Kind::UNPATCHED_GLOBAL, Kind::MIDI, Kind::PATCH_CABLE}) {
		CHECK_EQUAL(100, readControlValue(controlLayer(kind, true, true, true), &scalar, nullptr));
		CHECK_EQUAL(125, readControlValue(controlLayer(kind, true, true, false), &scalar, nullptr));
		CHECK_EQUAL(145, readControlValue(controlLayer(kind, true, false, true), &scalar, &automation));
	}
	CHECK_EQUAL(145, readControlValue(controlLayer(Kind::EXPRESSION, true, true, true), &scalar, &automation));
}

// A control's edit of an automated clip value (setClipValueFromControl()) leaves the baseline alone and moves the curve
// with it, keeping its offsets, its storage and its interpolation and override state, so playback carries on smoothly
// rather than restarting the ramp.
TEST(ParameterControlValueTests, ClipEditPreservesCurveAndLiveInterpolationState) {
	addCurve();
	auto* curve = automation.editNodes().get();
	curve->valueIncrementPerHalfTick = 3;
	curve->renewedOverridingAtTime = 1234;
	CHECK_EQUAL(145, setClipValueFromControl(scalar, automation, 150));
	automation.clipValueChangedLocally(nullptr);
	CHECK_EQUAL(100, preset);
	CHECK_EQUAL(150, scalar.getValue());
	CHECK_EQUAL(170, automation.getCurrentValue());
	CHECK_EQUAL(10, automation.editNodes().getElement(0)->offset);
	CHECK_EQUAL(30, automation.editNodes().getElement(1)->offset);
	POINTERS_EQUAL(curve, automation.editNodes().get());
	CHECK_EQUAL(3, curve->valueIncrementPerHalfTick);
	CHECK_EQUAL(1234, curve->renewedOverridingAtTime);
	automation.deleteAutomationBasicForSetup();
	CHECK_EQUAL(150, scalar.getValue());
	CHECK_EQUAL(150, automation.getCurrentValue());
}

// A clip value moved so far that its curve would exceed the parameter's range plays clamped but keeps the curve's
// offsets, so moving the clip value back restores the curve unchanged rather than flattened.
TEST(ParameterControlValueTests, ClipEditRetainsUnclampedCurveOvershoot) {
	addCurve();
	CHECK_EQUAL(145, setClipValueFromControl(scalar, automation, INT32_MAX));
	automation.clipValueChangedLocally(nullptr);
	CHECK_EQUAL(INT32_MAX, automation.getCurrentValue());
	CHECK_EQUAL(10, automation.editNodes().getElement(0)->offset);
	CHECK_EQUAL(30, automation.editNodes().getElement(1)->offset);
	CHECK_EQUAL(INT32_MAX, setClipValueFromControl(scalar, automation, 125));
	automation.clipValueChangedLocally(nullptr);
	CHECK_EQUAL(145, automation.getCurrentValue());
}

// A route's strength is edited by the same clip value operation as any parameter, so its automation moves with the
// strength and the baseline is left alone, as for other parameters.
TEST(ParameterControlValueTests, PatchCableEditUsesSameScalarOperation) {
	PatchCable cable;
	cable.clipValue.bindPreset(&preset);
	cable.clipValue.setValue(125);
	CHECK(cable.param.setNodeAtPos(0, 145, false) >= 0);
	CHECK_EQUAL(125, setClipValueFromControl(cable.clipValue, cable.param.data(), 150));
	cable.param.clipValueChangedLocally(nullptr);
	CHECK_EQUAL(100, preset);
	CHECK_EQUAL(170, cable.param.getValueAtPos(0, 32));
	CHECK_EQUAL(20, cable.param.nodeAt(0)->offset);
}

// Editing an AutoParam's nodes changes the live parameter, which its read-only view (AutoParam::data()) shows, with no
// node storage until the first node, so inspecting a parameter needn't give mutable access to it.
TEST(ParameterControlValueTests, EditingInterfaceUpdatesTheLiveParameterWithReadOnlyInspection) {
	AutoParam live;
	const auto& data = live.data();
	CHECK_EQUAL(0, data.nodeCount());
	POINTERS_EQUAL(nullptr, live.nodeStorageIdentity());
	CHECK(live.setNodeAtPos(0, 100, false) >= 0);
	CHECK(live.setNodeAtPos(16, 200, true) >= 0);
	CHECK_EQUAL(2, data.nodeCount());
	CHECK_EQUAL(100, live.getNodeValue(data.nodeAt(0)));
	CHECK_EQUAL(150, live.getValueAtPos(8, 32));
}

// Writing a parameter returns the value it wrote, which preset saving records as the saved baseline, and leaves the
// clip value unchanged.
TEST(ParameterControlValueTests, LiveParameterSerializationReportsTheWrittenValue) {
	PatchCable cable;
	cable.clipValue.setValue(125);
	MemorySerializer writer;
	CHECK_EQUAL(125, cable.param.writeToFile(writer, false));
	STRCMP_EQUAL("0x0000007D", writer.bytes.c_str());
	CHECK_EQUAL(125, cable.param.getClipValue());
}
