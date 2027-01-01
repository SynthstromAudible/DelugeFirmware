#include "CppUTest/TestHarness.h"
#include "mocks/attribute_io.h"
#include "modulation/midi/midi_param.h"
#include "modulation/midi/midi_param_vector.h"
#include "modulation/params/param_node.h"
#include <array>

TEST_GROUP(MIDIParamVectorTests) {
	std::array<int32_t, 256> preset{};
	MIDIParamVector params;

	void setup() override {
		preset.fill(100);
		params.bindPresetValues(preset.data());
	}
	void teardown() override {
		for (int i = 0; i < params.getNumElements(); ++i)
			params.getElement(i)->clearAutomation();
	}
};

// A CC parameter created in a MIDI clip starts at its preset's value for that CC rather than the default, so adding it
// doesn't make the CC jump.
TEST(MIDIParamVectorTests, NewParameterUsesBoundPreset) {
	auto* entry = params.getOrCreateParamFromCC(74, 0, true);
	CHECK(entry);
	CHECK_EQUAL(100, entry->param.getCurrentValue());
}

// Creating every CC from 255 down keeps one entry per CC in sorted order, internal CCs above 127 included, and asking
// for an existing CC returns its entry rather than adding another. A duplicate or misplaced entry would split a CC's
// value and automation between two parameters or hide it from lookup.
TEST(MIDIParamVectorTests, AllKeysRemainUniqueAndSortedIncludingAbove127) {
	for (int cc = 255; cc >= 0; --cc)
		CHECK(params.getOrCreateParamFromCC(cc, 0, true));
	CHECK_EQUAL(256, params.getNumElements());
	for (int cc = 0; cc < 256; ++cc) {
		auto* found = params.getParamFromCC(cc);
		CHECK(found);
		CHECK_EQUAL(static_cast<uint32_t>(cc), found->cc);
		POINTERS_EQUAL(params.getElement(cc), found);
		POINTERS_EQUAL(found, params.getOrCreateParamFromCC(cc, 0, true));
	}
	CHECK_EQUAL(256, params.getNumElements());
}

// A CC moved by inserting others keeps its clip value and automation, and its automation stays bound to its moved clip
// value, which stays bound to the preset: raising the preset raises both. A binding left at the old address would read
// freed memory.
TEST(MIDIParamVectorTests, InsertionRelocationPreservesScalarAndAutomationBinding) {
	auto* entry = params.getOrCreateParamFromCC(74);
	CHECK(entry);
	entry->clipValue.setValue(125);
	CHECK(entry->param.setNodeAtPos(0, 135, false) >= 0);
	CHECK(entry->grabValueFromPos(0, 32));
	for (int cc = 255; cc >= 0; --cc)
		CHECK(params.getOrCreateParamFromCC(cc));
	entry = params.getParamFromCC(74);
	CHECK(entry);
	CHECK_EQUAL(125, entry->param.getClipValue());
	CHECK_EQUAL(135, entry->param.getCurrentValue());
	preset[74] += 20;
	CHECK_EQUAL(145, entry->param.getClipValue());
	CHECK_EQUAL(155, entry->param.getCurrentValue());
}

// A CC moved by deleting another keeps its automation bound to its own clip value: editing the clip value moves the
// automation with it, and removing the automation leaves the edited value. Bound to the old slot, it would follow
// whatever entry now lies there.
TEST(MIDIParamVectorTests, DeletionRelocationRebindsSurvivingParameter) {
	CHECK(params.getOrCreateParamFromCC(1));
	auto* entry = params.getOrCreateParamFromCC(74);
	CHECK(entry);
	entry->clipValue.setValue(125);
	CHECK(entry->param.setNodeAtPos(0, 135, false) >= 0);
	CHECK(entry->grabValueFromPos(0, 32));
	params.deleteAtKey(1);
	entry = params.getParamFromCC(74);
	CHECK(entry);
	entry->clipValue.setValue(150);
	CHECK_EQUAL(160, entry->param.getCurrentValue());
	entry->clearAutomation();
	CHECK_EQUAL(150, entry->param.getCurrentValue());
}

// No parameter is created for a CC number outside 0 to 255, beyond any real or internal CC.
TEST(MIDIParamVectorTests, RejectsOutOfRangeKeys) {
	POINTERS_EQUAL(nullptr, params.getOrCreateParamFromCC(-1));
	POINTERS_EQUAL(nullptr, params.getOrCreateParamFromCC(256));
	CHECK_EQUAL(0, params.getNumElements());
}

// A CC detached from its preset keeps its clip value and automation after that preset is freed. Bound to another
// preset, it keeps the same values, which then follow the new preset rather than the freed one, and a CC created
// afterwards starts at the new preset's value.
TEST(MIDIParamVectorTests, DetachedBackupSurvivesPresetDestructionAndRebinding) {
	auto* oldPreset = new std::array<int32_t, 256>;
	oldPreset->fill(200);
	params.bindPresetValues(oldPreset->data());
	auto* entry = params.getOrCreateParamFromCC(74);
	entry->clipValue.setValue(225);
	CHECK(entry->param.setNodeAtPos(0, 235, false) >= 0);
	CHECK(entry->grabValueFromPos(0, 32));
	params.bindPresetValues(nullptr);
	delete oldPreset;
	CHECK_EQUAL(225, entry->param.getClipValue());
	CHECK_EQUAL(235, entry->param.getCurrentValue());
	params.bindPresetValues(preset.data());
	CHECK_EQUAL(225, entry->param.getClipValue());
	CHECK_EQUAL(235, entry->param.getCurrentValue());
	preset[74] += 10;
	CHECK_EQUAL(245, entry->param.getCurrentValue());
	CHECK_EQUAL(100, params.getOrCreateParamFromCC(75)->param.getCurrentValue());
}

// A clip value whose offset from its preset exceeds the 32-bit range, in either direction, keeps its whole unclamped
// value when detached, when its preset is freed and when bound to another, and its automation's offsets are unchanged.
// Losing the part hidden by saturation would change the clip's value once the preset moved back.
TEST(MIDIParamVectorTests, SaturatedBackupSurvivesOwnerDestructionAndRebinding) {
	for (bool negative : {false, true}) {
		auto* original = new std::array<int32_t, 256>;
		original->fill(negative ? INT32_MAX : INT32_MIN);
		params.bindPresetValues(original->data());
		auto* entry = params.getOrCreateParamFromCC(74);
		entry->clipValue.setValue(negative ? INT32_MIN : INT32_MAX);
		CHECK(entry->param.setNodeAtPos(0, 0, false) >= 0);
		int64_t node = entry->param.nodeAt(0)->offset;
		(*original)[74] = negative ? INT32_MIN : INT32_MAX;
		int64_t scalar = entry->clipValue.getUnclampedValue();
		params.bindPresetValues(nullptr);
		delete original;
		CHECK_EQUAL(scalar, entry->clipValue.getUnclampedValue());
		preset[74] = negative ? INT32_MIN : INT32_MAX;
		params.bindPresetValues(preset.data());
		CHECK_EQUAL(scalar, entry->clipValue.getUnclampedValue());
		preset[74] = negative ? INT32_MAX : INT32_MIN;
		CHECK_EQUAL(negative ? INT32_MIN : INT32_MAX, entry->param.getClipValue());
		CHECK_EQUAL(node, entry->param.nodeAt(0)->offset);
	}
}

// A CC saved in the layered form (AutoParamData::writeLayeredToFile()) with a clip value beyond the 32-bit range loads
// back with that whole value and its automation's offset from it, and stays bound to its preset after the vector moves
// it: lowering the preset lowers the automated value.
TEST(MIDIParamVectorTests, LayeredStringSurvivesLoadAndVectorRelocation) {
	auto* entry = params.getOrCreateParamFromCC(74);
	CHECK(entry);
	entry->clipValue.setUnclampedValue(int64_t{INT32_MAX} + 1000);
	CHECK(entry->param.setNodeAtPos(0, INT32_MAX - 30, false) >= 0);
	MemorySerializer written;
	entry->param.writeLayeredToFile(written);
	entry->clearAutomation();
	entry->clipValue.setValue(0);
	MemoryDeserializer reader;
	reader.bytes = written.bytes;
	CHECK(entry->param.readLayeredFromFile(reader, 32) == Error::NONE);
	for (int cc = 255; cc >= 0; --cc) {
		CHECK(params.getOrCreateParamFromCC(cc));
	}
	entry = params.getParamFromCC(74);
	CHECK_EQUAL(int64_t{INT32_MAX} + 1000, entry->clipValue.getUnclampedValue());
	CHECK_EQUAL(-30, entry->param.nodeAt(0)->offset);
	preset[74] -= 2000;
	CHECK_EQUAL(INT32_MAX - 1030, entry->param.getValueAtPos(0, 32));
}

// Reading a control's value for a CC the clip lacks returns the preset's value, on every layer, without creating a
// parameter for it, and an out-of-range CC reads zero. Otherwise merely showing or reporting a CC would add parameters
// to the clip and use memory.
TEST(MIDIParamVectorTests, ControlReadDoesNotCreateMissingCCOrAllocateAutomation) {
	using deluge::modulation::params::ControlLayer;
	for (auto layer : {ControlLayer::PRESET, ControlLayer::CLIP, ControlLayer::LIVE}) {
		CHECK_EQUAL(100, params.getValueForControl(74, layer));
		CHECK_EQUAL(0, params.getNumElements());
	}
	CHECK_EQUAL(0, params.getValueForControl(-1, ControlLayer::PRESET));
	CHECK_EQUAL(0, params.getValueForControl(256, ControlLayer::CLIP));
}

// For an automated CC, a control reads the preset's value on the preset layer, the clip value on the clip layer and the
// automated value on the live layer, so each control shows the value it would edit.
TEST(MIDIParamVectorTests, ControlReadDistinguishesBaselineScalarAndAutomation) {
	using deluge::modulation::params::ControlLayer;
	auto* entry = params.getOrCreateParamFromCC(74);
	CHECK(entry);
	entry->clipValue.setValue(125);
	CHECK(entry->param.setNodeAtPos(0, 145, false) >= 0);
	CHECK(entry->grabValueFromPos(0, 32));
	CHECK_EQUAL(100, params.getValueForControl(74, ControlLayer::PRESET));
	CHECK_EQUAL(125, params.getValueForControl(74, ControlLayer::CLIP));
	CHECK_EQUAL(145, params.getValueForControl(74, ControlLayer::LIVE));
}
