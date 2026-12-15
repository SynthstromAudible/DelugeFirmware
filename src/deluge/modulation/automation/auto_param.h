/*
 * Copyright © 2016-2023 Synthstrom Audible Limited
 *
 * This file is part of The Synthstrom Audible Deluge Firmware.
 *
 * The Synthstrom Audible Deluge Firmware is free software: you can redistribute it and/or modify it under the
 * terms of the GNU General Public License as published by the Free Software Foundation,
 * either version 3 of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY;
 * without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along with this program.
 * If not, see <https://www.gnu.org/licenses/>.
 */

#pragma once
#include "model/action/action.h"
#include "modulation/automation/auto_param_data.h"
#include "modulation/automation/region_interpolation.h"
#include <type_traits>

class ModelStackWithAutoParam;
class CopiedParamAutomation;
struct StolenParamNodes;

// The current value a playback step moved a parameter from and to.
struct AutomationStep {
	int32_t oldValue = 0;
	int32_t newValue = 0;
};

// AutoParam inherits its storage privately: callers change a parameter only through its
// operations, and data() gives a read-only view of the storage.
class AutoParam : private AutoParamData {
public:
	AutoParam() = default;
	[[nodiscard]] const AutoParamData& data() const { return *this; }
	using AutoParamData::nodeAt;
	using AutoParamData::nodeCount;
	using AutoParamData::nodeStorageIdentity;
	using AutoParamData::searchNodes;

	using AutoParamData::getAutomationOffset;
#ifdef PARAMETER_RESOLVED_VERIFY
	using AutoParamData::holdsRampIn;
#endif
	using AutoParamData::getClipValue;
	using AutoParamData::getCurrentValue;
	using AutoParamData::getNodeValue;
	using AutoParamData::getUnclampedClipValue;
	using AutoParamData::getValueAtPos;
	using AutoParamData::getValueForClip;
	using AutoParamData::getValueForRender;
	using AutoParamData::isAutomated;
	using AutoParamData::writeLayeredToFile;
	using AutoParamData::writeToFile;
	int32_t getValueAtPos(uint32_t pos, ModelStackWithAutoParam const* modelStack, bool reversed = false);
	bool containsSomething(uint32_t neutralValue = 0);
	static bool containedSomethingBefore(bool wasAutomatedBefore, uint32_t valueBefore, uint32_t neutralValue = 0);
	int32_t getDistanceToNextNode(ModelStackWithAutoParam const* modelStack, int32_t pos, bool reversed);
	int32_t getValuePossiblyAtPos(int32_t pos, ModelStackWithAutoParam* modelStack);
	// The collection interpolation mode selects the active member of the playback increment union.
	// NOLINTBEGIN(cppcoreguidelines-pro-type-union-access)
	/// identifies if a parameter is currently interpolating
	[[nodiscard]] bool hasInterpolationIncrement(bool use_float_interpolation) const {
		const ParamNodeVector* curve = nodes.peek();
		if (curve == nullptr) {
			return false;
		}
		if (use_float_interpolation) [[unlikely]] {
			return curve->value_increment_per_half_tick_float != 0.0f;
		}
		return curve->valueIncrementPerHalfTick != 0;
	}
	// NOLINTEND(cppcoreguidelines-pro-type-union-access)
	using AutoParamData::grabValueFromPos;
	void setValueForLiveInput(int32_t value, ModelStackWithAutoParam const* modelStack, int32_t livePos = -1,
	                          bool mayDeleteNodesInLinearRun = true, bool doMPEMode = false);
	void setLiveValuePossiblyForRegion(int32_t value, ModelStackWithAutoParam const* modelStack, int32_t pos,
	                                   int32_t length, bool mayDeleteNodesInLinearRun = true);
	int32_t processCurrentPos(ModelStackWithAutoParam const* modelStack, bool reversed, bool didPinpong,
	                          bool mayInterpolate = true, bool mustUpdateValueAtEveryNode = false);
	// Sets a region to the parameter's value at its start, keeping the whole of it in the region's first node, which
	// a value clamped to the parameter's range would lose.
	void holdValueForRegion(uint32_t pos, uint32_t length, ModelStackWithAutoParam const* modelStack,
	                        RegionInterpolation interpolation = {});
	// Whether the node either side of pos, the one before it (left) or the one after, ramps: false with no nodes.
	[[nodiscard]] bool isNodeInterpolatedBeside(int32_t pos, bool left) const;
	// liveOffset, if given, is the whole offset the live value takes if the write sets it, e.g. when value is it
	// clamped. interpolation is the region's edges': only a step's write asks for it (ParamCollection::setStepValue()).
	void setValueForRegion(uint32_t pos, uint32_t length, int32_t value, ModelStackWithAutoParam const* modelStack,
	                       ActionType actionType = ActionType::NOTE_EDIT, int64_t const* liveOffset = nullptr,
	                       RegionInterpolation interpolation = {});
	// Each returns whether the current value changed. step receives the value before the tick, and
	// the value after it when it changed.
	// Interpolation does not announce its changes: slot, if given, receives the new render value.
	// inverse is PlaybackHandler::getTimePerInternalTickInverse(), read once per collection.
	// baselines_unchanged: no baseline has changed since this parameter was last ticked or read.
	// ramp_slot, if given with slot, is where the collection may hold this parameter's ramp.
	/// tick the interpolator by a number of samples - used for internal synths
	bool tickSamples(int32_t numSamples, uint32_t inverse, bool use_float_interpolation, bool baselines_unchanged,
	                 AutomationStep& step, int32_t* slot, int32_t* ramp_slot);
	/// tick the interpolator by a number of ticks - used for midi
	bool tickTicks(int32_t numTicks, bool use_float_interpolation, AutomationStep& step, int32_t* slot);
	void setPlayPos(uint32_t pos, ModelStackWithAutoParam const* modelStack, bool reversed);
	bool grabValueFromPos(uint32_t pos, ModelStackWithAutoParam const* modelStack);
	void generateRepeats(uint32_t oldLength, uint32_t newLength, bool shouldPingpong);
	Error beenCloned(bool copyAutomation, int32_t reverseDirectionWithLength);
	void copyOverridingFrom(AutoParam* otherParam);
	void trimToLength(uint32_t newLength, int32_t oldLength, Action* action, ModelStackWithAutoParam const* modelStack);
	void deleteAutomation(Action* action, ModelStackWithAutoParam const* modelStack, bool shouldNotify = true);
	void shiftValues(int32_t offset);
	void shiftParamVolumeByDB(float offset);
	void shiftHorizontally(int32_t amount, int32_t effectiveLength);
	void swapState(AutoParamState* state, ModelStackWithAutoParam const* modelStack);
	void copy(int32_t startPos, int32_t endPos, CopiedParamAutomation* copiedParamAutomation, bool isPatchCable,
	          ModelStackWithAutoParam const* modelStack);
	void paste(int32_t startPos, int32_t endPos, float scaleFactor, ModelStackWithAutoParam const* modelStack,
	           CopiedParamAutomation* copiedParamAutomation, bool isPatchCable);
	Error makeInterpolationGoodAgain(int32_t clipLength, int32_t quantizationRShift);
	void transposeCCValuesToChannelPressureValues();
	void deleteTime(int32_t startPos, int32_t lengthToDelete, ModelStackWithAutoParam* modelStack);
	void insertTime(int32_t pos, int32_t lengthToInsert);
	void removeInsertedTime(int32_t pos, int32_t lengthInserted);
	void appendParam(AutoParam* otherParam, int32_t oldLength, int32_t reverseThisRepeatWithLength,
	                 bool pingpongingGenerally);
	void nudgeNonInterpolatingNodesAtPos(int32_t pos, int32_t offset, int32_t lengthBeforeLoop, Action* action,
	                                     ModelStackWithAutoParam const* modelStack);
	/// Copies the nodes in [pos, pos + regionLength), wrapping at loopLength, into record for insertStolenNodes(),
	/// leaving this param unchanged. The caller owns record's nodes. False if there was no memory for them.
	bool copyNodes(int32_t pos, int32_t regionLength, int32_t loopLength, StolenParamNodes* record);
	void stealNodes(ModelStackWithAutoParam const* modelStack, int32_t pos, int32_t regionLength, int32_t loopLength,
	                Action* action, StolenParamNodes* stolenNodeRecord = nullptr);
	void insertStolenNodes(ModelStackWithAutoParam const* modelStack, int32_t pos, int32_t regionLength,
	                       int32_t loopLength, Action* action, StolenParamNodes* stolenNodeRecord);
	void moveRegionHorizontally(ModelStackWithAutoParam const* modelStack, int32_t pos, int32_t length, int32_t offset,
	                            int32_t lengthBeforeLoop, Action* action);
	void deleteNodesWithinRegion(ModelStackWithAutoParam const* modelStack, int32_t pos, int32_t length);
	// Clears a region to 0, as a note placed clears its expression up to the next note: a region covering the whole
	// loop leaves the parameter unautomated, at 0, where setValueForRegion() would automate it.
	void clearRegion(uint32_t pos, uint32_t length, ModelStackWithAutoParam const* modelStack);
	int32_t homogenizeRegion(ModelStackWithAutoParam const* modelStack, int32_t startPos, int32_t length,
	                         int32_t startValue, bool interpolateLeftNode, bool interpolateRightNode,
	                         int32_t effectiveLength, bool reversed, int32_t posAtWhichClipWillCut = 2147483647);
	void setCurrentValueWithNoReversionOrRecording(ModelStackWithAutoParam const* modelStack, int32_t value);
	void notifyPingpongOccurred(bool use_float_interpolation);
	void cloneFrom(AutoParam* other, bool copyAutomation) { AutoParamData::cloneFrom(other, copyAutomation); }
	using AutoParamData::bindClipValue;
	using AutoParamData::captureState;
	using AutoParamData::clipValueChangedLocally;
	using AutoParamData::deleteAutomationBasicForSetup;
	using AutoParamData::init;
	using AutoParamData::readFromFile;
	using AutoParamData::readLayeredFromFile;
	using AutoParamData::rebindClipValueAfterMove;
	using AutoParamData::setClipValueKeepingCurve;
	using AutoParamData::setCurrentValueBasicForSetup;
	using AutoParamData::setUnclampedClipValueKeepingCurve;
	using AutoParamData::storeHeldRamp;
	void releaseNodes() { nodes.empty(); }
	void forgetNodes() { nodes.init(); }
	using AutoParamData::cancelOverriding;
	using AutoParamData::clearAutomationOffset;
	using AutoParamData::resetInterpolationIncrement;
	using AutoParamData::setNodeAtPos;
	void testSequentiality(const char* code) { nodes.testSequentiality(code); }

private:
	struct NodeRegion {
		int32_t firstI;
		int32_t numBeforeWrap;
		int32_t numAfterWrap;
	};
	NodeRegion findNodeRegion(int32_t pos, int32_t regionLength, int32_t loopLength);
	bool copyNodeRegion(NodeRegion region, int32_t pos, int32_t loopLength, StolenParamNodes* record);
	// Sets the value a live input or an expression's reset gives the parameter. Only its own resolved render value
	// changes, so the other parameters and collections, e.g. of other playing tracks, keep theirs.
	void setLiveValue(int32_t value, ModelStackWithAutoParam const* modelStack);
	using AutoParamData::getOffsetAtPos;
	int64_t getOffsetAtPos(uint32_t pos, ModelStackWithAutoParam const* modelStack, bool reversed = false);
	bool deleteRedundantNodeInLinearRun(int32_t lastNodeInRunI, int32_t effectiveLength,
	                                    bool mayLoopAroundBackToEnd = true);
	void setupInterpolation(ModelStackWithAutoParam const* modelStack, ParamNode* nextNode, int32_t effectiveLength,
	                        int32_t currentPos, bool reversed);
	void homogenizeRegionTestSuccess(int32_t pos, int32_t regionEnd, int32_t startValue, bool interpolateStart,
	                                 bool interpolateEnd);
	void deleteNodesBeyondPos(int32_t pos);
	bool useFloatInterpolation(ModelStackWithAutoParam const* modelStack);
	void calculateInterpolationIncrement(int64_t half_distance, int32_t ticks_til_next_node,
	                                     bool use_float_interpolation);
	void potentiallyOverrideInterpolationIncrement(int32_t limit, bool use_float_interpolation);
	void reverseInterpolationIncrement(bool use_float_interpolation);
	int64_t consumeFloatInterpolationIncrement(float value_increment);
	bool applyValueIncrement(int64_t value_increment, AutomationStep& step, int32_t* slot);
	bool tickSamplesGeneral(int32_t numSamples, uint32_t inverse, bool use_float_interpolation, AutomationStep& step,
	                        int32_t* slot);
	static bool advanceHeldRamp(int32_t ramp_step, int32_t numSamples, uint32_t inverse, AutomationStep& step,
	                            int32_t* slot);
#ifdef PARAMETER_RESOLVED_VERIFY
	void verifyHeldRamp(int32_t old_value, const int32_t* slot, const int32_t* ramp_slot) const;
#endif
};
static_assert(sizeof(AutoParam) == 2 * sizeof(void*));
static_assert(std::is_standard_layout_v<AutoParam>);
static_assert(alignof(AutoParam) == alignof(AutoParamData));
