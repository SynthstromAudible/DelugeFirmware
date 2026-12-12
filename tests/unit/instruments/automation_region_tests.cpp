// Automation written over a region of a clip, as the automation editor writes a pad's.
#include "CppUTest/TestHarness.h"
#include "instruments.h"
#include "model/model_stack.h"
#include "modulation/automation/auto_param.h"
#include <array>
#include <cstdint>

TEST_GROUP(AutomationRegionTests){};

// One write sets a region, as the automation editor writes each pad's once
// (AutomationEditorLayoutModControllable::setAutomationParameterValue()). Writing a region whose first pad already has
// a node, and whose end doesn't, inserts a node at its end, which can move the nodes. homogenizeRegion() then set the
// first pad's node where the nodes had been, losing the edit, until it found that node again after the insert (#4615).
// The editor wrote each region twice to get past that. The nodes must move for the test to reach that case: it adds
// nodes until a write moves them.
TEST(AutomationRegionTests, OneWriteSetsARegionWhoseEndNodeMovesTheNodes) {
	constexpr int32_t kStart = 48;
	constexpr int32_t kLength = 3;
	constexpr int32_t kValue = 1 << 28;
	bool moved = false;
	for (int32_t before = 0; before < kStart && !moved; ++before) {
		Instruments world;
		std::array<char, MODEL_STACK_MAX_SIZE> memory{};
		ModelStackWithAutoParam* lane =
		    world.stack(memory)
		        ->addTimelineCounter(world.synth_clip)
		        ->addOtherTwoThingsButNoNoteRow(world.synth, &world.synth_clip->paramManager)
		        ->getPatchedAutoParamFromId(params::LOCAL_PAN);
		AutoParam* pan = lane->autoParam;
		for (int32_t pos = 0; pos < before; ++pos) {
			CHECK(pan->setNodeAtPos(pos, 0, false) >= 0);
		}
		CHECK(pan->setNodeAtPos(kStart, 0, false) >= 0);
		const void* nodes = pan->nodes.getElementAddress(0);
		pan->setValuePossiblyForRegion(kValue, lane, kStart, kLength);
		moved = pan->nodes.getElementAddress(0) != nodes;
		LONGS_EQUAL(kValue, pan->getValuePossiblyAtPos(kStart, lane));
		LONGS_EQUAL(kValue, pan->getValuePossiblyAtPos(kStart + kLength - 1, lane));
	}
	CHECK_TEXT(moved, "no write moved the nodes, so the test didn't reach the case it's for");
}
