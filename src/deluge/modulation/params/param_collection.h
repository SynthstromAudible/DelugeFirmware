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
#include <cstdint>

#include "modulation/automation/region_interpolation.h"
#include "modulation/params/param.h"

class ParamManagerForTimeline;
class Sound;
class InstrumentClip;
class Action;
struct AutoParamState;
class ParamNode;
class AutoParam;
class CopiedParamAutomation;
class TimelineCounter;
class Output;
class Clip;
class ModelStackWithAutoParam;
class ModelStackWithThreeMainThings;
class ClipParamValue;
class ModelStackWithParamId;
class ModelStackWithParamCollection;
class ParamCollectionSummary;

class ParamCollection {
public:
	ParamCollection(int32_t newObjectSize, ParamCollectionSummary* summary);
	virtual ~ParamCollection();

	virtual ClipParamValue* getClipValueStorage(int32_t /*paramId*/) { return nullptr; }
	// Sets a region of the stack's parameter, then gives the stack the parameter again: a write which leaves a
	// patch cable or MIDI CC without effect deletes it, which can move another into its place. False if it's gone.
	// interpolation is the region's edges' (AutoParam::setValueForRegion()).
	static bool setRegionValue(ModelStackWithAutoParam* modelStack, uint32_t pos, uint32_t length, int32_t value,
	                           RegionInterpolation interpolation = {});
	// As setRegionValue(), setting the region to the parameter's whole value at its start.
	static bool holdRegionValue(ModelStackWithAutoParam* modelStack, uint32_t pos, uint32_t length,
	                            RegionInterpolation interpolation = {});
	static bool controlsEditClipValue(ModelStackWithThreeMainThings const* modelStack);
	// Collections choose which value layer their normal panel controls edit.
	int32_t getValueForControl(ModelStackWithParamId const* modelStack);
	virtual int32_t getValueForControl(int32_t paramId, ModelStackWithThreeMainThings const* modelStack) = 0;
	// A MIDI controller following the parameter (MIDI Follow) shows what the mod-encoder indicators do: the value
	// playing while a control edits an automated parameter's clip value during playback, otherwise the layer a control
	// edits.
	bool controlFollowsPlayingValue(ModelStackWithAutoParam const* modelStack);
	int32_t getValueForFollow(ModelStackWithAutoParam const* modelStack);
	// Sets a value a controller following the parameter sent. One following the value playing sets the clip value
	// under the curve so the curve plays that value, moving the rest of the curve with it.
	void setValueFromFollow(int32_t value, ModelStackWithAutoParam const* modelStack);
	void setValueFromControl(int32_t value, ModelStackWithParamId const* modelStack, int32_t pos = 0,
	                         int32_t length = 0, bool mayDeleteNodesInLinearRun = true);

	virtual void beenCloned(bool copyAutomation, int32_t reverseDirectionWithLength = 0) = 0;

	/// tick interpolation by a number of ticks
	virtual void tickSamples(int32_t numSamples, ModelStackWithParamCollection* modelStack) = 0;

	/// tick interpolation by a number of ticks
	virtual void tickTicks(int32_t numSamples, ModelStackWithParamCollection* modelStack) = 0;
	virtual void setPlayPos(uint32_t pos, ModelStackWithParamCollection* modelStack, bool reversed);
	virtual void playbackHasEnded(ModelStackWithParamCollection* modelStack) = 0;
	virtual void grabValuesFromPos(uint32_t pos, ModelStackWithParamCollection* modelStack) = 0;
	virtual void generateRepeats(ModelStackWithParamCollection* modelStack, uint32_t oldLength, uint32_t newLength,
	                             bool shouldPingpong) = 0;
	virtual void appendParamCollection(ModelStackWithParamCollection* modelStack,
	                                   ModelStackWithParamCollection* otherModelStack, int32_t oldLength,
	                                   int32_t reverseThisRepeatWithLength, bool pingpongingGenerally) = 0;
	virtual void trimToLength(uint32_t newLength, ModelStackWithParamCollection* modelStack, Action* action,
	                          bool maySetupPatching) = 0;
	virtual void shiftHorizontally(ModelStackWithParamCollection* modelStack, int32_t amount,
	                               int32_t effectiveLength) = 0;
	virtual void processCurrentPos(ModelStackWithParamCollection* modelStack, int32_t ticksSinceLast, bool reversed,
	                               bool didPingpong, bool mayInterpolate) = 0;
	virtual void remotelySwapParamState(AutoParamState* state, ModelStackWithParamId* modelStack) = 0;
	virtual void deleteAllAutomation(Action* action, ModelStackWithParamCollection* modelStack) = 0;
	virtual void nudgeNonInterpolatingNodesAtPos(int32_t pos, int32_t offset, int32_t lengthBeforeLoop, Action* action,
	                                             ModelStackWithParamCollection* modelStack) = 0;
	virtual void
	notifyParamModifiedInSomeWay(ModelStackWithAutoParam const* modelStack, int32_t oldValue, bool automationChanged,
	                             bool automatedBefore,
	                             bool automatedNow); // Watch the heck out! This might delete the AutoParam in question.
	virtual ModelStackWithAutoParam* getAutoParamFromId(
	    ModelStackWithParamId* modelStack,
	    bool allowCreation = false) = 0; // You must not pass this any child class of ModelStackWithThreeMoreThings
	                                     // (wait why again?). May return NULL

	virtual bool mayParamInterpolate(int32_t paramId);
	virtual bool shouldInterpolateWithFloat(ModelStackWithParamId const* modelStack) { return false; }
	virtual bool shouldParamIndicateMiddleValue(ModelStackWithParamId const* modelStack) { return false; }
	virtual bool doesParamIdAllowAutomation(ModelStackWithParamId const* modelStack) { return true; }
	virtual bool shouldRecordUnautomatedParamChange(ModelStackWithParamId const* modelStack) { return true; }
	virtual int32_t paramValueToKnobPos(int32_t paramValue, ModelStackWithAutoParam* modelStack);
	virtual int32_t knobPosToParamValue(int32_t knobPos, ModelStackWithAutoParam* modelStack);
	virtual void notifyPingpongOccurred(ModelStackWithParamCollection* modelStack);
	virtual deluge::modulation::params::Kind getParamKind() = 0;

	const int32_t objectSize;
	int32_t ticksTilNextEvent;

private:
	// After a write which may have deleted the stack's parameter, looks it up again, updating the stack's autoParam
	// to the parameter's current one, or nullptr if it's gone. Returns whether it's still there.
	static bool findParamAgain(ModelStackWithAutoParam* modelStack);
};
