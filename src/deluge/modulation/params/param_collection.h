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
	static Output* getLinkedOutput(ModelStackWithThreeMainThings const* modelStack);
	// The same for a control of one parameter. While a quantized stutter runs, its rate control edits the
	// stutter's centred clip value rather than the shared baseline.
	static Output* getLinkedOutput(ModelStackWithThreeMainThings const* modelStack,
	                               deluge::modulation::params::Kind kind, int32_t id);
	static Output* getLinkedOutput(ModelStackWithParamId const* modelStack);
	// Sets a region of the stack's parameter, which must exist. A write which leaves a patch cable or MIDI CC without
	// effect deletes it, so the stack's parameter is looked up again afterwards: false if the write deleted it.
	// interpolation is the region's edges' (AutoParam::setValueForRegion()).
	static bool setRegionValue(ModelStackWithAutoParam* modelStack, uint32_t pos, uint32_t length, int32_t value,
	                           RegionInterpolation interpolation = {});
	// As setRegionValue(), setting the region to the parameter's whole value at its start.
	static bool holdRegionValue(ModelStackWithAutoParam* modelStack, uint32_t pos, uint32_t length,
	                            RegionInterpolation interpolation = {});
	// The width of a step's edge, which setStepValue() holds either side of a step, and of the node a pad at either end
	// of the automation editor's line writes.
	static constexpr int32_t kParamNodeWidth = 3;
	// Sets one step of the stack's parameter, which must exist, as a pad pressed in the automation editor sets it, and
	// as notes held in the clip view set their region: the step takes the value, and the automation either side keeps
	// its shape, the nodes beside the step held at their values with their interpolation. loopLength is the
	// automation's. False if holding the automation beside the step deleted the parameter (a patch cable or MIDI CC
	// left without effect), writing nothing; the step's own write can delete it too, so the stack's parameter is looked
	// up again afterwards.
	static bool setStepValue(ModelStackWithAutoParam* modelStack, uint32_t pos, uint32_t width, int32_t value,
	                         int32_t loopLength);
	static bool controlsEditClipValue(ModelStackWithThreeMainThings const* modelStack);
	// Whether a control's edit of this timeline's parameters records its automation: playback is recording into it,
	// and the edit isn't one which waited for a song's write (Output::SongWrite).
	static bool recordsAutomation(TimelineCounter const* timelineCounter);
	// Collections choose which value layer their normal panel controls edit.
	int32_t getValueForControl(ModelStackWithParamId const* modelStack);
	virtual int32_t getValueForControl(int32_t paramId, ModelStackWithThreeMainThings const* modelStack) = 0;
	// A MIDI controller following the parameter (MIDI Follow) shows what the mod-encoder indicators do: the value
	// playing while a control edits an automated parameter's clip value during playback, otherwise the layer a control
	// edits.
	bool controlFollowsPlayingValue(ModelStackWithAutoParam const* modelStack);
	int32_t getValueForFollow(ModelStackWithAutoParam const* modelStack);
	// The value every control shows of the parameter, and picks up from: its knob indicator, the automation editor,
	// performance view, MIDI Follow. At pos, where a pad, region or held note selects one (pos >= 0), its automation's
	// value there; otherwise getValueForFollow(), so a clip selected while another plays shows the clip value a turn
	// edits, not the last value its automation reached.
	int32_t getValueToShow(ModelStackWithAutoParam* modelStack, int32_t pos);
	// Sets a value a controller following the parameter sent. One following the value playing sets the clip value
	// under the curve so the curve plays that value, moving the rest of the curve with it.
	void setValueFromFollow(int32_t value, ModelStackWithAutoParam const* modelStack);
	// After an edit, the knob position a controller following the parameter shows: what the parameter has, as the edit
	// may have failed, e.g. a linked edit without a cable slot in another clip, or deleted it.
	int32_t knobPosForFollow(ModelStackWithAutoParam* modelStack);
	// False if the edit was refused, showing why, e.g. a linked edit without a cable slot in another clip.
	bool setValueFromControl(int32_t value, ModelStackWithParamId const* modelStack, int32_t pos = 0,
	                         int32_t length = 0, bool mayDeleteNodesInLinearRun = true);
	// As setValueFromControl() of a region, for the notes held in the clip view, from the first's start to the last's
	// end: written as setStepValue() writes a step. The region wraps round to the automation's start if the automation
	// loops with the notes' row, rowLength long, and otherwise stops at its end.
	bool setStepFromControl(int32_t value, ModelStackWithParamId const* modelStack, uint32_t pos, uint32_t width,
	                        uint32_t rowLength);

	virtual void beenCloned(bool copyAutomation, int32_t reverseDirectionWithLength = 0) = 0;
	// Storage a collection keeps in a block of its own, which a clone needs a new block for before beenCloned().
	[[nodiscard]] virtual uint32_t separateStorageSize() const { return 0; }
	// A clone's block of separateStorageSize() bytes, given to it before beenCloned().
	virtual void adoptSeparateStorage(void* /*storage*/) {}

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
	// Announces that a parameter's value and/or automation may have changed. If the parameter lost its
	// automation, first removes its automation offset; then reads its current value and passes it to
	// notifyParamValueModified(). Watch the heck out! This might delete the AutoParam in question.
	void notifyParamModifiedInSomeWay(ModelStackWithAutoParam const* modelStack, int32_t oldValue,
	                                  bool automationChanged, bool automatedBefore, bool automatedNow);
	// The same announcement, for callers which already know the parameter's new current value, such as
	// playback ticks. Does not clear the automation offset. Watch the heck out! This might delete the
	// AutoParam in question: PatchCableSet deletes a cable whose strength and automation become zero.
	virtual void notifyParamValueModified(ModelStackWithAutoParam const* modelStack, int32_t oldValue, int32_t newValue,
	                                      bool automationChanged, bool automatedBefore, bool automatedNow);
	virtual ModelStackWithAutoParam* getAutoParamFromId(
	    ModelStackWithParamId* modelStack,
	    bool allowCreation = false) = 0; // You must not pass this any child class of ModelStackWithThreeMoreThings
	                                     // (wait why again?). May return NULL

	virtual bool mayParamInterpolate(int32_t paramId);
	virtual bool shouldInterpolateWithFloat(ModelStackWithParamId const* modelStack) { return false; }
	virtual bool shouldParamIndicateMiddleValue(ModelStackWithParamId const* modelStack) { return false; }
	virtual bool shouldRecordUnautomatedParamChange(ModelStackWithParamId const* modelStack) { return true; }
	virtual int32_t paramValueToKnobPos(int32_t paramValue, ModelStackWithAutoParam* modelStack);
	virtual int32_t knobPosToParamValue(int32_t knobPos, ModelStackWithAutoParam* modelStack);
	virtual void notifyPingpongOccurred(ModelStackWithParamCollection* modelStack);
	// After a control set a parameter's clip value with ClipParamValue::setValueForOwner(). Collections
	// which know where they hold the parameter's resolved value invalidate only that parameter.
	virtual void clipValueChanged(ModelStackWithAutoParam const* modelStack);
	// Where the collection holds the parameter's resolved render value, if it does.
	virtual int32_t* resolvedValueSlot(int32_t /*paramId*/) { return nullptr; }
	virtual deluge::modulation::params::Kind getParamKind() = 0;

	// Something worked out from the render values, kept here so that a render needn't read them (cold memory) to know
	// it, e.g. which of a sound's effects its params have on. Zero when there's none: a value changing forgets it.
	// Playback changes automated parameters without that, so it mustn't be used while one it depends on is automated.
	// Changes that only move the epoch forget it when the render values are next brought up to date, so do that first.
	[[nodiscard]] uint8_t valuesNote() const { return valuesNote_; }
	void noteValues(uint8_t note) const { valuesNote_ = note; }

	const int32_t objectSize;
	int32_t ticksTilNextEvent;

protected:
	void setRenderValues(int32_t* values) {
		renderValues_ = values;
		renderVersion_ = 0;
		valuesNote_ = 0;
	}
	[[nodiscard]] int32_t* renderValues() const { return renderValues_; }
	[[nodiscard]] uint32_t* renderVersionStorage() const { return &renderVersion_; }
	// The step array, for rendering, which reads only this and so never allocates. It's allocated, once, through
	// prepareRampSteps() as the collection first has automation: ParamSet::paramHasAutomationNow() (an edit, recording,
	// paste, undo or load), PatchCableSet::setupPatching() and PatchCableSet::notifyParamValueModified() for an
	// automated route, and beenCloned() for a copy with automation, which makes its own.
	// It's null if the collection has no automation yet, if allocating it failed (not retried), or if some path marked
	// a parameter automated without those hooks. A null array changes no value: each tick then advances a ramp from
	// its curve (AutoParam::tickSamples()) instead of adding the step the collection holds, which is only slightly
	// slower.
	[[nodiscard]] int32_t* allocatedRampSteps() const { return rampSteps_; }
	// The step array, allocating it if the collection hasn't one yet: only prepareRampSteps() uses this. Null if that
	// failed, which isn't retried.
	int32_t* rampSteps(int32_t count) {
		return (rampSteps_ != nullptr || rampStepsFailed_) ? rampSteps_ : allocateRampSteps(count);
	}
	// Allocates the step array where a collection gains or takes on automation, e.g. an edit, a load or a clone, so
	// the first tick to hold a ramp, which runs while rendering, finds it there.
	void prepareRampSteps(int32_t count) { static_cast<void>(rampSteps(count)); }
	// For a clone, whose copied pointer is its source's.
	void forgetRampSteps() {
		rampSteps_ = nullptr;
		rampStepsFailed_ = false;
	}

private:
	// The stack's parameter for a control's write, created if the collection lacks it (a route or MIDI CC): nullptr,
	// showing why, if it can't be.
	ModelStackWithAutoParam* autoParamToWrite(ModelStackWithParamId const* modelStack);
	// After a write which may have deleted the stack's parameter, looks it up again, updating the stack's autoParam
	// to the parameter's current one, or nullptr if it's gone. Returns whether it's still there.
	static bool findParamAgain(ModelStackWithAutoParam* modelStack);
	friend class ParamRenderValues;
	// For collections rendering reads through ParamRenderValues: the values resolved from the
	// layers, refreshed whenever parameter_value_epoch moves. Playback loops keep the parameters
	// they advance up to date.
	int32_t* renderValues_ = nullptr;
	mutable uint32_t renderVersion_ = 0;
	// Steps of ramps held for parameters with interpolating automation, indexed like
	// renderValues_. Allocated when the collection first has automation; a clone allocates its own.
	int32_t* rampSteps_ = nullptr;
	bool rampStepsFailed_ = false;
	mutable uint8_t valuesNote_ = 0;
	[[gnu::noinline]] int32_t* allocateRampSteps(int32_t count);
};
