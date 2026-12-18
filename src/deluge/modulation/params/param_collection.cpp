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

#include "modulation/params/param_collection.h"
#include "definitions_cxx.hpp"
#include "gui/views/view.h"
#include "hid/display/display.h"
#include "memory/general_memory_allocator.h"
#include "model/action/action_logger.h"
#include "model/clip/clip.h"
#include "model/mod_controllable/mod_controllable.h"
#include "model/model_stack.h"
#include "model/output.h"
#include "model/song/song.h"
#include "model/timeline_counter.h"
#include "modulation/automation/auto_param.h"
#include "modulation/params/param_control.h"
#include "modulation/params/param_control_value.h"
#include "modulation/params/param_manager.h"
#include "modulation/patch/patch_cable_set.h"
#include "playback/playback_handler.h"
#include <algorithm>
#include <cstring>
#include <optional>

ParamCollection::ParamCollection(int32_t newObjectSize, ParamCollectionSummary* summary) : objectSize(newObjectSize) {
	for (int32_t i = 0; i < kMaxNumUnsignedIntegerstoRepAllParams; i++) { // Just do both even if we're only using one.
		summary->whichParamsAreAutomated[i] = 0;
	}

	for (int32_t i = 0; i < kMaxNumUnsignedIntegerstoRepAllParams; i++) { // Just do both even if we're only using one.
		summary->whichParamsAreInterpolating[i] = 0;
	}
}

ParamCollection::~ParamCollection() {
	if (rampSteps_ != nullptr) {
		delugeDealloc(rampSteps_);
	}
}

int32_t* ParamCollection::allocateRampSteps(int32_t count) {
	void* memory = GeneralMemoryAllocator::get().allocMaxSpeed(count * sizeof(int32_t));
	if (memory != nullptr) {
		std::memset(memory, 0, count * sizeof(int32_t));
		rampSteps_ = static_cast<int32_t*>(memory);
	}
	else {
		rampStepsFailed_ = true;
	}
	return rampSteps_;
}

bool ParamCollection::recordsAutomation(TimelineCounter const* timelineCounter) {
	// An edit made from input which waited for a song's write didn't record as the input arrived: it doesn't now.
	return !Output::SongWrite::replaying() && playbackHandler.isEitherClockActive()
	       && (playbackHandler.ticksLeftInCountIn == 0) && playbackHandler.recording != RecordingMode::OFF
	       && timelineCounter != nullptr && timelineCounter->armedForRecording
	       && timelineCounter->isPlayingAutomationNow();
}

bool ParamCollection::controlsEditClipValue(ModelStackWithThreeMainThings const* modelStack) {
	return !recordsAutomation(modelStack->getTimelineCounterAllowNull());
}

Output* ParamCollection::getLinkedOutput(ModelStackWithThreeMainThings const* modelStack) {
	auto* timeline = modelStack->getTimelineCounterAllowNull();
	if ((timeline == nullptr) || timeline == modelStack->song || !controlsEditClipValue(modelStack)) {
		return nullptr;
	}
	auto* output = static_cast<Clip*>(timeline)->output;
	return (output != nullptr) && output->trackLink ? output : nullptr;
}

Output* ParamCollection::getLinkedOutput(ModelStackWithThreeMainThings const* modelStack,
                                         deluge::modulation::params::Kind kind, int32_t id) {
	using deluge::modulation::params::Kind;
	Output* output = getLinkedOutput(modelStack);
	if (output != nullptr && id == deluge::modulation::params::UNPATCHED_STUTTER_RATE
	    && (kind == Kind::UNPATCHED_SOUND || kind == Kind::UNPATCHED_GLOBAL) && modelStack->modControllable != nullptr
	    && modelStack->modControllable->isQuantizedStuttering()) {
		return nullptr;
	}
	return output;
}

Output* ParamCollection::getLinkedOutput(ModelStackWithParamId const* modelStack) {
	// A knob with nothing assigned, e.g. a MIDI clip's knob without a CC, has no collection.
	if (modelStack->paramCollection == nullptr) {
		return getLinkedOutput(static_cast<ModelStackWithThreeMainThings const*>(modelStack));
	}
	return getLinkedOutput(modelStack, modelStack->paramCollection->getParamKind(), modelStack->paramId);
}

bool ParamCollection::findParamAgain(ModelStackWithAutoParam* modelStack) {
	// The write can delete a patch cable or MIDI CC left without effect, moving another cable into its slot, so
	// autoParam may point at that other cable. The lookup, without creating, writes into the same stack: its
	// autoParam becomes the parameter's current one, or nullptr if it's gone.
	ModelStackWithAutoParam* found = modelStack->paramCollection->getAutoParamFromId(modelStack, false);
	return found->autoParam != nullptr;
}

bool ParamCollection::setRegionValue(ModelStackWithAutoParam* modelStack, uint32_t pos, uint32_t length, int32_t value,
                                     RegionInterpolation interpolation) {
	modelStack->autoParam->setValueForRegion(pos, length, value, modelStack, ActionType::NOTE_EDIT, nullptr,
	                                         interpolation);
	return findParamAgain(modelStack);
}

PLACE_SDRAM_TEXT bool ParamCollection::holdRegionValue(ModelStackWithAutoParam* modelStack, uint32_t pos,
                                                       uint32_t length, RegionInterpolation interpolation) {
	modelStack->autoParam->holdValueForRegion(pos, length, modelStack, interpolation);
	return findParamAgain(modelStack);
}

bool ParamCollection::setStepValue(ModelStackWithAutoParam* modelStack, uint32_t pos, uint32_t width, int32_t value,
                                   int32_t loopLength) {
	// The nodes either side of the step, if they ramp, would ramp to the step's new value: they're written again at
	// their values with their interpolation, so only the step changes.
	const RegionInterpolation around{.before = modelStack->autoParam->isNodeInterpolatedBeside(pos, true),
	                                 .after = modelStack->autoParam->isNodeInterpolatedBeside(pos, false)};
	// Each keeps the whole of its value, which may lie past the parameter's range.
	const int32_t left = static_cast<int32_t>(pos) - kParamNodeWidth;
	if (left >= 0 && !holdRegionValue(modelStack, left, kParamNodeWidth, around)) {
		return false;
	}
	const int32_t right = static_cast<int32_t>(pos) + kParamNodeWidth;
	if (right < loopLength && !holdRegionValue(modelStack, right, kParamNodeWidth, around)) {
		return false;
	}
	// A whole-loop write of zero deletes a route, so nothing after this may assume it's still there.
	setRegionValue(modelStack, pos, width, value);
	return true;
}

int32_t ParamCollection::getValueForControl(ModelStackWithParamId const* modelStack) {
	return getValueForControl(modelStack->paramId, modelStack);
}

PLACE_SDRAM_TEXT bool ParamCollection::controlFollowsPlayingValue(ModelStackWithAutoParam const* modelStack) {
	using namespace deluge::modulation::params;
	// As live input, only a parameter whose automation is playing now: not one of a clip held while another plays.
	if (modelStack->autoParam == nullptr || !modelStack->autoParam->isAutomated()
	    || !playbackHandler.isEitherClockActive()
	    || (modelStack->timelineCounterIsSet() && !modelStack->getTimelineCounter()->isPlayingAutomationNow())) {
		return false;
	}
	auto kind = getParamKind();
	return controlLayer(kind, getClipValueStorage(modelStack->paramId) != nullptr, controlsEditClipValue(modelStack),
	                    getLinkedOutput(modelStack, kind, modelStack->paramId) != nullptr)
	       == ControlLayer::CLIP;
}

PLACE_SDRAM_TEXT int32_t ParamCollection::getValueForFollow(ModelStackWithAutoParam const* modelStack) {
	return controlFollowsPlayingValue(modelStack) ? modelStack->autoParam->getCurrentValue()
	                                              : getValueForControl(modelStack);
}

PLACE_SDRAM_TEXT int32_t ParamCollection::getValueToShow(ModelStackWithAutoParam* modelStack, int32_t pos) {
	// A route or CC the clip lacks has no automation to read: it shows the value a control reads.
	return pos >= 0 && modelStack->autoParam != nullptr ? modelStack->autoParam->getValueAtPos(pos, modelStack)
	                                                    : getValueForFollow(modelStack);
}

PLACE_SDRAM_TEXT int32_t ParamCollection::knobPosForFollow(ModelStackWithAutoParam* modelStack) {
	// An edit which deleted the parameter can leave autoParam at a cable or CC moved into its place. Whether the value
	// playing is followed is decided by the parameter's own clip value, which it no longer has, so that's never read.
	return paramValueToKnobPos(getValueForFollow(modelStack), modelStack);
}

PLACE_SDRAM_TEXT void ParamCollection::setValueFromFollow(int32_t value, ModelStackWithAutoParam const* modelStack) {
	using namespace deluge::modulation::params;
	// Absolute automation, e.g. the song's tempo, takes the value as live input does.
	if (controlFollowsPlayingValue(modelStack) && !hasAbsoluteAutomation(getParamKind(), modelStack->paramId)) {
		// The clip value under the curve which plays the value sent. Solved from the curve's whole offset, not by how
		// far the clamped value playing moved, so a curve pushed past the range doesn't lose what lies past it, and
		// sending the same value again changes nothing.
		int64_t target = int64_t{value} - modelStack->autoParam->getAutomationOffset();
		if (getParamKind() == Kind::PATCH_CABLE) {
			target = std::clamp<int64_t>(target, -PatchCable::kMaxStrength, PatchCable::kMaxStrength);
		}
		value = ClipParamValue::resolve(target);
	}
	setValueFromControl(value, modelStack);
}

PLACE_SDRAM_TEXT bool ParamCollection::setValueFromControl(int32_t value, ModelStackWithParamId const* modelStack,
                                                           int32_t pos, int32_t length,
                                                           bool mayDeleteNodesInLinearRun) {
	using namespace deluge::modulation::params;
	auto* clip = getClipValueStorage(modelStack->paramId);
	auto* output = getLinkedOutput(modelStack);
	auto layer = controlLayer(getParamKind(), true, controlsEditClipValue(modelStack), output != nullptr,
	                          length != 0 && modelStack->timelineCounterIsSet());
	if (layer == ControlLayer::PRESET) {
		// Routes the edit creates in clips lacking it take the polarity of the edited clip's, so switching clips
		// doesn't change the modulation.
		std::optional<Output::CreatedRoutePolarity> polarity;
		if (getParamKind() == Kind::PATCH_CABLE) {
			polarity.emplace(static_cast<PatchCableSet*>(this), modelStack->paramId);
		}
		Error error = output->setPresetParameter(modelStack->song, modelStack->modControllable, getParamKind(),
		                                         modelStack->paramId, value);
		if (error != Error::NONE) {
			display->displayError(error);
			return false;
		}
		return true;
	}
	// An edit of absolute automation overrides or records it, like live input, rather than moving it with the scalar.
	bool absolute = hasAbsoluteAutomation(getParamKind(), modelStack->paramId);
	// Avoid even resolving AutoParam for a scalar edit which changes nothing.
	if (layer == ControlLayer::CLIP && !absolute && clip != nullptr && value == clip->getValue()) {
		return true;
	}
	auto* param_stack = autoParamToWrite(modelStack);
	if (param_stack == nullptr) {
		return false;
	}
	// A route or MIDI CC the edit has just created has its clip value now, which its undo record keeps with the
	// route's polarity.
	clip = getClipValueStorage(modelStack->paramId);
	if (layer == ControlLayer::REGION) {
		param_stack->autoParam->setValueForRegion(pos, length, value, param_stack);
		return true;
	}
	if (layer == ControlLayer::LIVE || absolute || clip == nullptr) {
		param_stack->autoParam->setValueForLiveInput(value, param_stack, -1, mayDeleteNodesInLinearRun);
		return true;
	}
	bool automated = param_stack->autoParam->isAutomated();
	if (param_stack->autoParam->getCurrentValue() != value || automated) {
		actionLogger.recordClipValueChange(param_stack);
	}
	// A clip value is read only by its own parameter, so invalidate just that parameter.
	int32_t old_value = setClipValueFromControl(*clip, param_stack->autoParam->data(), value);
	clipValueChanged(param_stack);
	if (automated) {
		view.notifyParamAutomationOccurred(param_stack->paramManager);
	}
	notifyParamModifiedInSomeWay(param_stack, old_value, false, automated, automated);
	return true;
}

PLACE_SDRAM_TEXT bool ParamCollection::setStepFromControl(int32_t value, ModelStackWithParamId const* modelStack,
                                                          uint32_t pos, uint32_t width, uint32_t rowLength) {
	auto* param_stack = autoParamToWrite(modelStack);
	if (param_stack == nullptr) {
		return false;
	}
	// A note held on a row longer than its clip can start past the end of the clip's automation, which has nothing
	// there.
	const auto loop_length = static_cast<uint32_t>(param_stack->getLoopLength());
	if (pos >= loop_length || width == 0) {
		return true;
	}
	// Notes running past their row's end carry on at its start, as the region does round automation which loops with
	// the row. Automation looping at another length, as a clip's on a row longer than it, plays its start with
	// another part of the row, so the region stops at its end.
	if (rowLength != loop_length) {
		width = std::min(width, loop_length - pos);
	}
	setStepValue(param_stack, pos, width, value, static_cast<int32_t>(loop_length));
	return true;
}

ModelStackWithAutoParam* ParamCollection::autoParamToWrite(ModelStackWithParamId const* modelStack) {
	using namespace deluge::modulation::params;
	auto* param_stack = getAutoParamFromId(modelStack->addAutoParam(nullptr), true);
	if (param_stack->autoParam == nullptr) {
		// A route the edit would create needs a free cable slot, and anything it creates memory.
		bool full = getParamKind() == Kind::PATCH_CABLE
		            && static_cast<PatchCableSet*>(this)->numPatchCables >= kMaxNumPatchCables;
		display->displayError(full ? Error::TOO_MANY_PATCH_CABLES : Error::INSUFFICIENT_RAM);
		return nullptr;
	}
	return param_stack;
}

void ParamCollection::notifyParamModifiedInSomeWay(ModelStackWithAutoParam const* modelStack, int32_t oldValue,
                                                   bool automationChanged, bool automatedBefore, bool automatedNow) {
	if (automatedBefore && !automatedNow) {
		modelStack->autoParam->clearAutomationOffset();
	}
	notifyParamValueModified(modelStack, oldValue, modelStack->autoParam->getCurrentValue(), automationChanged,
	                         automatedBefore, automatedNow);
}

void ParamCollection::notifyParamValueModified(ModelStackWithAutoParam const* modelStack, int32_t oldValue,
                                               int32_t newValue, bool automationChanged,
                                               [[maybe_unused]] bool automatedBefore, bool automatedNow) {

	bool current_value_changed = (oldValue != newValue);
	if (current_value_changed || automationChanged) {
		modelStack->paramManager->notifyParamModifiedInSomeWay(modelStack, static_cast<int32_t>(current_value_changed),
		                                                       automationChanged, automatedNow);
	}

	if (automationChanged && automatedNow) {
		ticksTilNextEvent = 0;
	}
}

bool ParamCollection::mayParamInterpolate(int32_t paramId) {
	return true;
}

int32_t ParamCollection::paramValueToKnobPos(int32_t paramValue, ModelStackWithAutoParam* modelStack) {
	if (paramValue >= (int32_t)(0x80000000 - (1 << 24))) {
		return 64;
	}
	return (paramValue + (1 << 24)) >> 25;
}

int32_t ParamCollection::knobPosToParamValue(int32_t knobPos, ModelStackWithAutoParam* modelStack) {
	int32_t paramValue = 2147483647;
	if (knobPos < 64) {
		paramValue = knobPos << 25;
	}
	return paramValue;
}

void ParamCollection::setPlayPos(uint32_t pos, ModelStackWithParamCollection* modelStack, bool reversed) {
	ticksTilNextEvent = 0;
}

void ParamCollection::clipValueChanged(ModelStackWithAutoParam const* /*modelStack*/) {
	parameterBaselinesChanged();
}

void ParamCollection::notifyPingpongOccurred(ModelStackWithParamCollection* modelStack) {
	ticksTilNextEvent = 0;
}
