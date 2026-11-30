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

#include "modulation/patch/patch_cable_set.h"
#include "definitions_cxx.hpp"
#include "gui/views/view.h"
#include "io/midi/midi_device.h"
#include "memory/general_memory_allocator.h"
#include "model/action/action_logger.h"
#include "model/clip/instrument_clip.h"
#include "model/model_stack.h"
#include "modulation/automation/auto_param_access.h"
#include "modulation/params/param_control_value.h"
#include "modulation/params/patch_cable_preset_values.h"
#include "modulation/patch/patch_cable.h"
#include "playback/mode/playback_mode.h"
#include "playback/playback_handler.h"
#include "processing/engines/audio_engine.h"
#include "processing/sound/sound.h"
#include "storage/preset_save_values.h"
#include "storage/storage_manager.h"
#include "util/algorithm/quick_sorter.h"
#include "util/misc.h"
#include <array>
#include <string.h>

namespace params = deluge::modulation::params;

void flagCable(uint32_t* flags, int32_t c) {
	int32_t idx;
	if constexpr (kNumUnsignedIntegersToRepPatchCables > 1) {
		idx = c >> 5;
	}
	else {
		idx = 0;
	}
	flags[idx] |= ((uint32_t)1 << (c & 31));
}

void unflagCable(uint32_t* flags, int32_t c) {
	int32_t idx;
	if constexpr (kNumUnsignedIntegersToRepPatchCables > 1) {
		idx = c >> 5;
	}
	else {
		idx = 0;
	}
	flags[idx] &= ~((uint32_t)1 << (c & 31));
}

inline void PatchCableSet::freeDestinationMemory(bool destructing) {
	for (int32_t g = 0; g < 2; g++) {
		if (destinations[g]) {
			delugeDealloc(destinations[g]);
			if (!destructing) {
				destinations[g] = nullptr;
			}
		}
	}
}

PatchCableSet::PatchCableSet(ParamCollectionSummary* summary) : ParamCollection(sizeof(PatchCableSet), summary) {
	numUsablePatchCables = 0;
	numPatchCables = 0;
	destinations[GLOBALITY_LOCAL] = nullptr;
	destinations[GLOBALITY_GLOBAL] = nullptr;
}

PatchCableSet::~PatchCableSet() {
	freeDestinationMemory(true);
}

bool PatchCableSet::isSourcePatchedToSomething(PatchSource s) {
	uint32_t sourcesPatchedToSomething =
	    sourcesPatchedToAnything[GLOBALITY_LOCAL] | sourcesPatchedToAnything[GLOBALITY_GLOBAL];
	return sourcesPatchedToSomething & (1 << util::to_underlying(s));
}

// To be called when setupPatching() hasn't been called yet
bool PatchCableSet::isSourcePatchedToSomethingManuallyCheckCables(PatchSource s) {
	for (int32_t c = 0; c < numPatchCables; c++) {
		if (patchCables[c].from == s) {
			return true;
		}
	}

	return false;
}

bool PatchCableSet::doesParamHaveSomethingPatchedToIt(int32_t p) {
	return getDestinationForParam(p);
}

void PatchCableSet::storeHeldRamps() {
	for (auto& cable : patchCables) {
		AutoParamOwnership(cable.param).storeHeldRamp();
	}
}

void PatchCableSet::swapCables(int32_t c1, int32_t c2) {
	// Ramps are held by cable index.
	AutoParamOwnership(patchCables[c1].param).storeHeldRamp();
	AutoParamOwnership(patchCables[c2].param).storeHeldRamp();
	char temp[sizeof(PatchCable)];

	memcpy(&temp, &patchCables[c1], sizeof(PatchCable));
	memcpy(&patchCables[c1], &patchCables[c2], sizeof(PatchCable));
	memcpy(&patchCables[c2], &temp, sizeof(PatchCable));
	AutoParamOwnership(patchCables[c1].param).rebindClipValueAfterMove(&patchCables[c1].clipValue);
	AutoParamOwnership(patchCables[c2].param).rebindClipValueAfterMove(&patchCables[c2].clipValue);
}

Destination* PatchCableSet::getDestinationForParam(int32_t p) {
	int32_t globality = (p < params::FIRST_GLOBAL) ? GLOBALITY_LOCAL : GLOBALITY_GLOBAL;

	// Special case - no Destinations at all
	if (!destinations[globality]) {
		return nullptr;
	}

	ParamDescriptor destinationParamDescriptor;
	destinationParamDescriptor.setToHaveParamOnly(p);

	// TODO: don't just linear search. But then, there won't be more than like 4 Destinations usually....
	for (Destination* destination = &destinations[globality][0]; destination->sources; destination++) {
		if (destination->destinationParamDescriptor == destinationParamDescriptor) {
			return destination;
		}
	}
	return nullptr;
}

const int32_t neutralRangeAdjustmentValue = 536870912;
extern int32_t rangeFinalValues[];

void PatchCableSet::refreshResolved() const {
	for (int32_t c = 0; c < kMaxNumPatchCables; ++c) {
		resolvedStrengths_[c] = patchCables[c].param.getValueForRender();
	}
	resolvedVersion_ = parameter_value_epoch;
#ifdef PARAMETER_RESOLVED_VERIFY
	parameterVerifyRefreshes = parameterVerifyRefreshes + 1;
#endif
}

void PatchCableSet::setupPatching(ModelStackWithParamCollection const* modelStack) {
	// Cables may have been added, moved or removed directly. Ramps are held by cable index.
	storeHeldRamps();
	parameterValuesChanged();
	if (presetValues_ != nullptr) {
		bindPresetValues(presetValues_);
	}

	// Deallocate any old memory
	freeDestinationMemory(false);

	// Allocate new memory - max size we might need
	for (int32_t g = 0; g < 2; g++) {
		destinations[g] =
		    (Destination*)GeneralMemoryAllocator::get().allocMaxSpeed(sizeof(Destination) * (kMaxNumPatchCables + 1));

		// If couldn't...
		if (!destinations[g]) {

			// If we'd got the first one successfully, deallocate it again
			if (g == 1) {
				delugeDealloc(destinations[0]);
				destinations[0] = nullptr;
			}

			// And get out
			return;
		}
	}

	int32_t numPotentiallyUsablePatchCables = numPatchCables;

	// Reorder patch cables so the usable ones are first. Look at each one in turn...
	for (numUsablePatchCables = 0; numUsablePatchCables < numPotentiallyUsablePatchCables; numUsablePatchCables++) {

		// If not usable, try and find one at the end to swap with
		if (!patchCableIsUsable(numUsablePatchCables, modelStack)) {
			while (true) {
				numPotentiallyUsablePatchCables--;
				if (numPotentiallyUsablePatchCables == numUsablePatchCables) {
					goto numUsablePatchCablesWorkedOut;
				}

				if (patchCableIsUsable(numPotentiallyUsablePatchCables, modelStack)) {
					swapCables(numPotentiallyUsablePatchCables, numUsablePatchCables);
					break;
				}
			}
		}
	}

numUsablePatchCablesWorkedOut:

	// Do another pass, ensuring that for every range-adjust*ing* cable, its destination range-adjust*ed* cable actually
	// exists.
	for (int32_t c = 0; c < numUsablePatchCables; c++) {
goAgainWithoutIncrement:
		ParamDescriptor* ourDescriptor = &patchCables[c].destinationParamDescriptor;

		// Initialize this other stuff at the same time:
		patchCables[c].rangeAdjustmentPointer = &neutralRangeAdjustmentValue;

		// If range-adjust*ing*...
		if (!ourDescriptor->isJustAParam()) {

			// Find the range-adjust*ed* cable, whose range/depth we're adjusting.
			int32_t destinationCableIndex = getPatchCableIndex(ourDescriptor->getBottomLevelSource(),
			                                                   ourDescriptor->getDestination(), nullptr, false);

			// If doesn't exist, make this range-adjust*ing* cable "unusable".
			if (destinationCableIndex == 255) {
				numUsablePatchCables--;
				if (numUsablePatchCables == c) {
					break;
				}
				swapCables(c, numUsablePatchCables);
				goto goAgainWithoutIncrement;
			}
		}
	}

	int32_t numDestinations[2];
	numDestinations[GLOBALITY_LOCAL] = 0;
	numDestinations[GLOBALITY_GLOBAL] = 0;
	sourcesPatchedToAnything[GLOBALITY_LOCAL] = 0;
	sourcesPatchedToAnything[GLOBALITY_GLOBAL] = 0;

	// Group cables by destination and create Destination objects
	for (int32_t c = 0; c < numUsablePatchCables;) {

		ParamDescriptor destinationParamDescriptor = patchCables[c].destinationParamDescriptor;
		int32_t p = destinationParamDescriptor.getJustTheParam();
		int32_t globality = (p < params::FIRST_GLOBAL) ? GLOBALITY_LOCAL : GLOBALITY_GLOBAL;

		// Remember that this is the first cable for the param
		destinations[globality][numDestinations[globality]].destinationParamDescriptor = destinationParamDescriptor;
		destinations[globality][numDestinations[globality]].firstCable = c;
		uint32_t sources = 1 << util::to_underlying(patchCables[c].from);

		// Go through the rest of the cables and see which ones want grouping with this one (due to same destination
		// descriptor).
		for (int32_t c2 = c + 1; c2 < numUsablePatchCables; c2++) {

			// If same destination descriptor...
			if (patchCables[c2].destinationParamDescriptor == destinationParamDescriptor) {

				sources |= (1 << util::to_underlying(patchCables[c2].from));

				c++; // Always keep c pointing to the first one we haven't investigated yet

				if (c2 != c) {
					swapCables(c2, c); // If this wasn't the "first next" cable, do a swap
				}
			}
		}

		// Move on, and store that this was the end of this grouping
		c++;
		destinations[globality][numDestinations[globality]].endCable = c;
		destinations[globality][numDestinations[globality]].sources = sources;
		sourcesPatchedToAnything[globality] |= sources; // Collect this info
		numDestinations[globality]++;
	}

	// Finish stuff up, for each globality
	for (int32_t globality = 0; globality < 2; globality++) {

		// If no Destinations here at all, free memory
		if (!numDestinations[globality]) {
			delugeDealloc(destinations[globality]);
			destinations[globality] = nullptr;
		}

		// Otherwise...
		else {

			// Probably shorten memory, from max size which we allocated
			if (numDestinations[globality] < kMaxNumPatchCables) {
				GeneralMemoryAllocator::get().shortenRight(destinations[globality],
				                                           sizeof(Destination) * (numDestinations[globality] + 1));
			}

			// Write the "end of list" marker
			destinations[globality][numDestinations[globality]].sources = 0;
			destinations[globality][numDestinations[globality]].destinationParamDescriptor.setToNull();

			// Sort the Destinations by their DestinationDescriptor. That's just the Destinations that we're sorting -
			// not the actual cables, which are just grouped by param but we don't care about their order otherwise.
			if (numDestinations[globality] >= 2) {
				QuickSorter quickSorter(sizeof(Destination), 32,
				                        destinations[globality]); // Pretty sure 32 is right? Was previously 16, which I
				                                                  // guess worked because we
				// currently only have "destinations" containing up to one source and one param
				// (i.e. the destination is another cable, whose range/depth we're controlling).
				quickSorter.sort(numDestinations[globality]);
			}

			// For each range-adjusting Destination...
			Destination* destination = destinations[globality];
			int32_t i = 0;
			for (; destination->destinationParamDescriptor.data < (uint32_t)0xFFFFFF00; destination++) {

				ParamDescriptor cableDestination = destination->destinationParamDescriptor.getDestination();

				// Get the cable whose range we're adjusting to store a reference back to the one adjusting its range
				int32_t c = getPatchCableIndex(destination->destinationParamDescriptor.getBottomLevelSource(),
				                               cableDestination);
				if (c != 255) {
					patchCables[c].rangeAdjustmentPointer = &rangeFinalValues[i];
				}

				// Ensure that any changes to the range/depth (because of sources patched to the range/depth, i.e. the
				// cable we're looking at right now) also cause the cable whose range/depth we're adjusting (and so also
				// the param that that goes to) to recompute.
				Destination* thatDestination = destination + 1;
				Destination* const destinationsEnd = &destinations[globality][numDestinations[globality]];
				while (thatDestination < destinationsEnd
				       && thatDestination->destinationParamDescriptor != cableDestination) {
					thatDestination++;
				}

				// If getting here, well I previously fixed a bug where sometimes the range-adjust*ed* cable was not
				// "allowed", so was not present here, but the adjust*ing* cable still was here, which this code can't
				// handle. Don't write past the end of the array - just skip linking it.
				if (thatDestination >= destinationsEnd) {
					if constexpr (ALPHA_OR_BETA_VERSION) {
						FREEZE_WITH_ERROR("E434");
					}
				}
				else {
					thatDestination->sources |= destination->sources;
				}

				// And, any time the cable whose range we're adjusting recomputes, we need to also recompute its range
				// so that that value is handy.
				// TODO: if we ever wanted to allow another level of range-adjustment, this would probably need
				// expanding.
				destination->sources |=
				    1 << util::to_underlying(destination->destinationParamDescriptor.getBottomLevelSource());

				i++;
			}
		}
	}

	// Also, as we've just re-arranged patched cables, we need to check again whether any have interpolation active, or
	// are even automated.
	modelStack->summary->resetAutomationRecord(kNumUnsignedIntegersToRepPatchCables - 1);
	modelStack->summary->resetInterpolationRecord(kNumUnsignedIntegersToRepPatchCables - 1);

	for (int32_t c = 0; c < numUsablePatchCables; c++) {

		if (patchCables[c].param.isAutomated()) {
			flagCable(modelStack->summary->whichParamsAreAutomated, c);

			int32_t paramId = getParamId(patchCables[c].destinationParamDescriptor, patchCables[c].from);
			if (patchCables[c].param.hasInterpolationIncrement(
			        shouldInterpolateWithFloat(modelStack->addParamId(paramId)))) {
				flagCable(modelStack->summary->whichParamsAreInterpolating, c);
			}
		}
	}
}

// Searches unusable ones too
bool PatchCableSet::doesDestinationDescriptorHaveAnyCables(ParamDescriptor destinationParamDescriptor) {
	for (int32_t c = 0; c < numPatchCables; c++) {
		if (patchCables[c].destinationParamDescriptor == destinationParamDescriptor) {
			return true;
		}
	}
	return false;
}

bool PatchCableSet::isSourcePatchedToDestinationDescriptorVolumeInspecific(PatchSource s,
                                                                           ParamDescriptor destinationParamDescriptor) {
	if (destinationParamDescriptor.getJustTheParam() == params::GLOBAL_VOLUME_POST_FX) {

		if (getPatchCableIndex(s, destinationParamDescriptor) != 255) {
			return true;
		}

		destinationParamDescriptor.changeParam(params::GLOBAL_VOLUME_POST_REVERB_SEND);

		if (getPatchCableIndex(s, destinationParamDescriptor) != 255) {
			return true;
		}

		destinationParamDescriptor.changeParam(params::LOCAL_VOLUME);

		return (getPatchCableIndex(s, destinationParamDescriptor) != 255);
	}
	else {
		return (getPatchCableIndex(s, destinationParamDescriptor) != 255);
	}
}

bool PatchCableSet::isAnySourcePatchedToParamVolumeInspecific(ParamDescriptor destinationParamDescriptor) {

	if (destinationParamDescriptor.getJustTheParam() == params::GLOBAL_VOLUME_POST_FX) {

		if (doesDestinationDescriptorHaveAnyCables(destinationParamDescriptor)) {
			return true;
		}

		destinationParamDescriptor.changeParam(params::GLOBAL_VOLUME_POST_REVERB_SEND);

		if (doesDestinationDescriptorHaveAnyCables(destinationParamDescriptor)) {
			return true;
		}

		destinationParamDescriptor.changeParam(params::LOCAL_VOLUME);

		return (doesDestinationDescriptorHaveAnyCables(destinationParamDescriptor));
	}
	else {
		return (doesDestinationDescriptorHaveAnyCables(destinationParamDescriptor));
	}
}

// Returns the index of the cable going from this source to this param, if one exists - even if it's not usable.
// If one doesn't exist, it creates one, and this may involve overwriting an unusable one
// Only need to supply a ModelStack if createIfNotFound == true AND you want to allow setupPatching to be called (which
// you should, unless you're going to do it yourself).
uint8_t PatchCableSet::getPatchCableIndex(PatchSource from, ParamDescriptor destinationParamDescriptor,
                                          ModelStackWithParamCollection const* modelStack, bool createIfNotFound) {
	int32_t c;
	for (c = 0; c < numPatchCables; c++) {
		if (patchCables[c].from == from && patchCables[c].destinationParamDescriptor == destinationParamDescriptor) {
			return c;
		}
	}

	// If no patch cable exists for this combination yet, try to create one - if we're allowed
	if (!createIfNotFound) {
		return 255;
	}

	// If all patch cables are full up, see if we can overwrite an "unusable" one
	if (numPatchCables >= kMaxNumPatchCables) {
		/* Deactivated - what if we overwrote one currently being edited in the SoundEditor? Just fail for now
		 *
		if (numUsablePatchCables < maxNumPatchCables) {
		    c = numUsablePatchCables;
		    goto claimPatchCable;
		}
		 */

		// Or if there was no space even there, fail.
		return 255;
	}

	// Or, if there was an actual blank space, just use that
	else {
		c = numPatchCables++;
claimPatchCable:
		int32_t baseline =
		    presetValues_ != nullptr ? *presetValues_->find(getParamId(destinationParamDescriptor, from)) : 0;
		patchCables[c].initAmount(baseline);
		patchCables[c].from = from;
		patchCables[c].destinationParamDescriptor = destinationParamDescriptor;
		patchCables[c].setDefaultPolarity();
		// Re-setup the patching, to place this cable where it needs to be
		if (modelStack) {
			setupPatching(modelStack);
		}

		// And since that will have shuffled the cables around, we need to get our one's index again
		for (c = 0; c < numPatchCables; c++) {
			if (patchCables[c].from == from
			    && patchCables[c].destinationParamDescriptor == destinationParamDescriptor) {
				return c;
			}
		}
	}

	// Shouldn't ever get here, but just in case...
	return 255;
}

PLACE_SDRAM_TEXT void PatchCableSet::deleteRoute(ModelStackWithParamCollection const* modelStack, int32_t paramId) {
	PatchSource source = PatchSource::NOT_AVAILABLE;
	ParamDescriptor destination;
	dissectParamId(paramId, &destination, &source);
	uint8_t c = getPatchCableIndex(source, destination);
	if (c == 255) {
		return;
	}
	// Patching may write further fields onto the stack it's given while reordering cables.
	auto local_stack = *modelStack;
	deletePatchCable(&local_stack, c);
	if (!modelStack->timelineCounterIsSet()
	    || static_cast<Clip*>(modelStack->getTimelineCounter())->isActiveOnOutput()) {
		static_cast<Sound*>(modelStack->modControllable)
		    ->recalculatePatchingToParam(destination.getJustTheParam(),
		                                 static_cast<ParamManagerForTimeline*>(modelStack->paramManager));
	}
}

void PatchCableSet::deletePatchCable(ModelStackWithParamCollection const* modelStack, uint8_t c) {
	if (c >= numPatchCables) {
		return; // Could probably happen. (Still?)
	}
	// Ramps are held by cable index.
	storeHeldRamps();
	AutoParamOwnership(patchCables[c].param)
	    .deleteAutomationBasicForSetup(); // No need to record what's happening - we kind of know that
	                                      // there's no automation left anyway...
	patchCables[c].makeUnusable();
	setupPatching(modelStack);

	// The to-be-deleted cable now exists in the "unusable" section of the list of cables. Find it
	for (int32_t c = numUsablePatchCables; c < numPatchCables - 1; c++) {
		if (patchCables[c].destinationParamDescriptor.isNull()) {
			memcpy(&patchCables[c], &patchCables[numPatchCables - 1], sizeof(PatchCable));
			AutoParamOwnership(patchCables[c].param).rebindClipValueAfterMove(&patchCables[c].clipValue);
			// The moved cable's automation now belongs to slot c - don't let the old slot free it too
			AutoParamOwnership(patchCables[numPatchCables - 1].param).forgetNodes();
			break;
		}
	}
	numPatchCables--;
}

bool PatchCableSet::patchCableIsUsable(uint8_t c, ModelStackWithThreeMainThings const* modelStack) {
	ParamDescriptor* ourDescriptor = &patchCables[c].destinationParamDescriptor;

	if (ourDescriptor->isNull()) {
		return false; // When would this ever be the case?
	}

	// An unresolved range placeholder: readPatchCablesFromFile() rewrites these into
	// (param, source) form when it can identify the range-adjusted cable; a leftover
	// bare PLACEHOLDER_RANGE (e.g. from old-firmware files whose "range" cables can't
	// be resolved) must never reach the patcher — PLACEHOLDER_RANGE (89) classifies as
	// a "global param" and the patcher would index paramFinalValues[89 - FIRST_GLOBAL],
	// 34 entries out of bounds (a silent memory-corrupting write on hardware).
	if (ourDescriptor->isSetToParamWithNoSource(params::PLACEHOLDER_RANGE)) {
		return false;
	}

	int32_t p = ourDescriptor->getJustTheParam();

	// If a range-adjusting cable, we'll go by whether the cable that it adjusts is allowed. This is nearly perfect and
	// will eliminate some stuff now. And our caller will do a further pass to check that the corresponding
	// range-adjust*ed* cable actually exists.
	PatchSource s = ourDescriptor->getTopLevelSource();

	// Or, if not a range-adjusting cable, do the normal thing.
	if (s == PatchSource::NOT_AVAILABLE) {
		s = patchCables[c].from;
	}
	return (((Sound*)modelStack->modControllable)->maySourcePatchToParam(s, p, modelStack->paramManager)
	        == PatchCableAcceptance::ALLOWED);
}

int32_t PatchCableSet::getModifiedPatchCableAmount(int32_t c, int32_t p) {
	// For some params, we square the cable strength, to make it slope up more slowly at first, so we have access
	// to small effects as well as big
	int32_t output;
	int32_t amount = getStrengthForRender(c);
	switch (p) {
	case params::LOCAL_PITCH_ADJUST:
	case params::LOCAL_OSC_A_PITCH_ADJUST:
	case params::LOCAL_OSC_B_PITCH_ADJUST:
	case params::LOCAL_MODULATOR_0_PITCH_ADJUST:
	case params::LOCAL_MODULATOR_1_PITCH_ADJUST:
	case params::GLOBAL_DELAY_RATE:
		output = (amount >> 15) * (amount >> 16);
		if (amount < 0) {
			output = -output;
		}

		if (p == params::LOCAL_PITCH_ADJUST) {
			// If patching to master pitch, adjust range so that, on max range, the velocity-editing steps correspond
			// with whole semitones
			if (patchCables[c].from == PatchSource::VELOCITY) {
				// output = (output / 3 << 1);
				output = multiply_32x32_rshift32_rounded(output, 1431655765) << 1;
			}
			else {
				output = multiply_32x32_rshift32_rounded(output, 1518500250)
				         << 1; // Divides by square root of 2. Gives us 3 octaves of shifting rather than 4
			}
		}

		return output;
	default:
		return amount;
	}
}

// No need to supply Sound if you don't need setupPatching() to be called now (cos you're gonna call it later)
void PatchCableSet::removeAllPatchingToParam(ModelStackWithParamCollection* modelStack, uint8_t p) {
	for (int32_t c = 0; c < numPatchCables; c++) {
		if (patchCables[c].destinationParamDescriptor.getJustTheParam()
		    == p) { // May as well remove any range-adjusting cables too
			deletePatchCable(modelStack, c);
		}
	}
}

#define FOR_EACH_FLAGGED_PARAM(whichParams)                                                                            \
	for (int32_t i = kNumUnsignedIntegersToRepPatchCables - 1; i >= 0; i--) {                                          \
		uint32_t whichParamsHere = whichParams[i];                                                                     \
		while (whichParamsHere) {                                                                                      \
			int32_t whichBit = 31 - clz(whichParamsHere);                                                              \
			whichParamsHere &= ~((uint32_t)1 << whichBit);                                                             \
			int32_t c = whichBit + (i << 5);

#define FOR_EACH_PARAM_END                                                                                             \
	}                                                                                                                  \
	}

void PatchCableSet::tickSamples(int32_t numSamples, ModelStackWithParamCollection* modelStack) {
	uint32_t inverse = playbackHandler.getTimePerInternalTickInverse();
	// Ramps held in parameters were started against the baselines of the last tick.
	uint32_t baseline_epoch = parameter_baseline_epoch;
	bool baselines_unchanged = tickedBaselineEpoch_ == baseline_epoch;
	int32_t* ramps = rampSteps(kMaxNumPatchCables);

	FOR_EACH_FLAGGED_PARAM(modelStack->summary->whichParamsAreInterpolating)

	AutoParam* param = &patchCables[c].param;
	int32_t paramId = getParamId(patchCables[c].destinationParamDescriptor, patchCables[c].from);

	ModelStackWithAutoParam* modelStackWithAutoParam = modelStack->addAutoParam(paramId, param);

	AutomationStep step;
	bool should_notify =
	    AutoParamPlayback(*param).tickSamples(numSamples, inverse, shouldInterpolateWithFloat(modelStackWithAutoParam),
	                                          baselines_unchanged && parameter_baseline_epoch == baseline_epoch, step,
	                                          &resolvedStrengths_[c], (ramps != nullptr) ? &ramps[c] : nullptr);
	if (should_notify) { // Should always actually be true...
		notifyParamValueModified(modelStackWithAutoParam, step.oldValue, step.newValue, false, true, true);
	}

	FOR_EACH_PARAM_END
	tickedBaselineEpoch_ = baseline_epoch;
}

void PatchCableSet::setPlayPos(uint32_t pos, ModelStackWithParamCollection* modelStack, bool reversed) {

	FOR_EACH_FLAGGED_PARAM(modelStack->summary->whichParamsAreAutomated)

	AutoParam* param = &patchCables[c].param;
	int32_t paramId = getParamId(patchCables[c].destinationParamDescriptor, patchCables[c].from);
	ModelStackWithAutoParam* modelStackWithAutoParam = modelStack->addAutoParam(paramId, param);

	int32_t oldValue = param->getCurrentValue();
	{
		ParameterPlaybackScope scope(param->data(), &resolvedStrengths_[c]);
		AutoParamPlayback(*param).setPlayPos(pos, modelStackWithAutoParam, reversed);
	}

	FOR_EACH_PARAM_END

	ParamCollection::setPlayPos(pos, modelStack, reversed);
}

void PatchCableSet::playbackHasEnded(ModelStackWithParamCollection* modelStack) {

	FOR_EACH_FLAGGED_PARAM(modelStack->summary->whichParamsAreInterpolating)

	AutoParamPlayback(patchCables[c].param).resetInterpolationIncrement();

	FOR_EACH_PARAM_END

	modelStack->summary->resetInterpolationRecord(kNumUnsignedIntegersToRepPatchCables - 1);
}

void PatchCableSet::grabValuesFromPos(uint32_t pos, ModelStackWithParamCollection* modelStack) {

	FOR_EACH_FLAGGED_PARAM(modelStack->summary->whichParamsAreAutomated)

	AutoParam* param = &patchCables[c].param;
	int32_t oldValue = param->getCurrentValue();
	int32_t paramId = getParamId(patchCables[c].destinationParamDescriptor, patchCables[c].from);
	ModelStackWithAutoParam* modelStackWithAutoParam = modelStack->addAutoParam(paramId, param);
	bool should_notify = false;
	{
		ParameterPlaybackScope scope(param->data(), &resolvedStrengths_[c]);
		should_notify = AutoParamPlayback(*param).grabValueFromPos(pos, modelStackWithAutoParam);
	}
	if (should_notify) {
		notifyParamModifiedInSomeWay(modelStackWithAutoParam, oldValue, false, true, true);
	}

	FOR_EACH_PARAM_END
}

void PatchCableSet::generateRepeats(ModelStackWithParamCollection* modelStack, uint32_t oldLength, uint32_t newLength,
                                    bool shouldPingpong) {

	FOR_EACH_FLAGGED_PARAM(modelStack->summary->whichParamsAreAutomated)

	patchCables[c].param.automation().generateRepeats(oldLength, newLength, shouldPingpong);

	FOR_EACH_PARAM_END
}

void PatchCableSet::appendParamCollection(ModelStackWithParamCollection* modelStack,
                                          ModelStackWithParamCollection* otherModelStack, int32_t oldLength,
                                          int32_t reverseThisRepeatWithLength, bool pingpongingGenerally) {
	PatchCableSet* otherPatchCableSet = (PatchCableSet*)otherModelStack->paramCollection;

	FOR_EACH_FLAGGED_PARAM(
	    otherModelStack->summary->whichParamsAreAutomated) // Iterate through the *other* ParamManager's stuff

	PatchSource s = otherPatchCableSet->patchCables[c].from;
	int32_t i = getPatchCableIndex(s, otherPatchCableSet->patchCables[c].destinationParamDescriptor);

	if (i != 255) {
		patchCables[i].param.automation().appendParam(&otherPatchCableSet->patchCables[c].param, oldLength,
		                                              reverseThisRepeatWithLength, pingpongingGenerally);
	}

	FOR_EACH_PARAM_END

	ticksTilNextEvent = 0;
}

void PatchCableSet::trimToLength(uint32_t newLength, ModelStackWithParamCollection* modelStack, Action* action,
                                 bool maySetupPatching) {

	bool anyStoppedBeingAutomated = false;

	FOR_EACH_FLAGGED_PARAM(modelStack->summary->whichParamsAreAutomated)

	int32_t paramId = getParamId(patchCables[c].destinationParamDescriptor, patchCables[c].from);
	AutoParam* param = &patchCables[c].param;

	ModelStackWithAutoParam* modelStackWithAutoParam = modelStack->addAutoParam(paramId, param);
	param->automation().trimToLength(newLength, action, modelStackWithAutoParam);

	if (!param->hasInterpolationIncrement(shouldInterpolateWithFloat(modelStackWithAutoParam))) {
		unflagCable(modelStack->summary->whichParamsAreInterpolating, c);

		bool stillAutomated = param->isAutomated();
		if (!stillAutomated) {
			anyStoppedBeingAutomated = true;
			unflagCable(modelStack->summary->whichParamsAreAutomated, c);
		}
	}

	FOR_EACH_PARAM_END

	if (maySetupPatching && anyStoppedBeingAutomated) {
		// In case the absence of automation here, presumably in conjunction with a value of 0, means this Cable is now
		// inconsequential and can be deleted.
		setupPatching(modelStack);
	}

	ticksTilNextEvent = 0;
}

void PatchCableSet::shiftHorizontally(ModelStackWithParamCollection* modelStack, int32_t amount,
                                      int32_t effectiveLength) {
	FOR_EACH_FLAGGED_PARAM(modelStack->summary->whichParamsAreAutomated)
	patchCables[c].param.automation().shiftHorizontally(amount, effectiveLength);
	FOR_EACH_PARAM_END
}

AutoParam* PatchCableSet::getParam(ModelStackWithParamCollection const* modelStack, PatchSource s,
                                   ParamDescriptor destinationParamDescriptor, bool allowCreation) {
	int32_t index = getPatchCableIndex(s, destinationParamDescriptor, modelStack, allowCreation);
	if (index == 255) {
		return nullptr;
	}
	return &patchCables[index].param;
}

// Might return a ModelStack with NULL autoParam - check for that!
ModelStackWithAutoParam* PatchCableSet::getAutoParamFromId(ModelStackWithParamId* modelStack, bool allowCreation) {
	PatchSource s;
	ParamDescriptor paramDescriptor;
	dissectParamId(modelStack->paramId, &paramDescriptor, &s);
	AutoParam* autoParam = getParam(modelStack, s, paramDescriptor, allowCreation);
	return modelStack->addAutoParam(autoParam);
}

void PatchCableSet::processCurrentPos(ModelStackWithParamCollection* modelStack, int32_t ticksSkipped, bool reversed,
                                      bool didPingpong, bool mayInterpolate) {

	ticksTilNextEvent -= ticksSkipped;

	if (ticksTilNextEvent <= 0) {

		modelStack->summary->resetInterpolationRecord(kNumUnsignedIntegersToRepPatchCables
		                                              - 1); // We'll repopulate this.

		ticksTilNextEvent = 2147483647;

		FOR_EACH_FLAGGED_PARAM(modelStack->summary->whichParamsAreAutomated)
		int32_t paramId = getParamId(patchCables[c].destinationParamDescriptor, patchCables[c].from);
		AutoParam* param = &patchCables[c].param;
		ModelStackWithAutoParam* modelStackWithAutoParam = modelStack->addAutoParam(paramId, param);

		ParameterPlaybackScope scope(param->data(), &resolvedStrengths_[c]);
		int32_t ticks_til_next_event_this_cable =
		    AutoParamPlayback(*param).processCurrentPos(modelStackWithAutoParam, reversed, didPingpong);
		ticksTilNextEvent = std::min(ticksTilNextEvent, ticks_til_next_event_this_cable);

		if (param->hasInterpolationIncrement(shouldInterpolateWithFloat(modelStackWithAutoParam))) {
			flagCable(modelStack->summary->whichParamsAreInterpolating, c);
		}
		FOR_EACH_PARAM_END
	}
}

void PatchCableSet::beenCloned(bool copyAutomation, int32_t reverseDirectionWithLength) {
	resolvedVersion_ = 0;
	// The source's ramps stay with it.
	forgetRampSteps();
	int32_t c;
	for (c = 0; c < numUsablePatchCables; c++) {
		AutoParamOwnership(patchCables[c].param).rebindClipValueAfterMove(&patchCables[c].clipValue);
		AutoParamOwnership(patchCables[c].param).beenCloned(copyAutomation, reverseDirectionWithLength);
	}

	// This initialization avoids a rare crash! (Ok that comment was from ages ago; not sure about now.)
	for (; c < kMaxNumPatchCables; c++) {
		AutoParamOwnership(patchCables[c].param).rebindClipValueAfterMove(&patchCables[c].clipValue);
		AutoParamOwnership(patchCables[c].param).init();
	}

	// These pointers to allocated memory need that memory cloned.
	// If we knew we'd be calling setupPatching() again for this new clone, we wouldn't need to do this - we could just
	// set these pointers to NULL. But this doesn't always happen.

	Destination* newDestinations[2];
	newDestinations[GLOBALITY_LOCAL] = nullptr;
	newDestinations[GLOBALITY_GLOBAL] = nullptr;

	// Allocate new memory - max size we might need
	for (int32_t g = 0; g < 2; g++) {
		if (!destinations[g]) {
			continue;
		}

		// TODO: this is more than we'll soon realise we need - we should really shorten it again afterwards.
		newDestinations[g] =
		    (Destination*)GeneralMemoryAllocator::get().allocMaxSpeed(sizeof(Destination) * (kMaxNumPatchCables + 1));

		// If couldn't...
		if (!newDestinations[g]) {

			// If we'd got the first one successfully, deallocate it again
			if (g == 1) {
				delugeDealloc(newDestinations[0]);
				newDestinations[0] = nullptr;
			}

			// And get out
			goto done;
		}

		// Copy the memory
		Destination* from = destinations[g];
		Destination* to = newDestinations[g];
		while (true) {
			*to = *from;
			if (!from->sources) {
				break; // Stop *after* copying the terminating "0".
			}

			from++;
			to++;
		}
	}

done:
	destinations[GLOBALITY_LOCAL] = newDestinations[GLOBALITY_LOCAL];
	destinations[GLOBALITY_GLOBAL] = newDestinations[GLOBALITY_GLOBAL];
}

PLACE_SDRAM_TEXT void PatchCableSet::readPatchCablesFromFile(Deserializer& reader, int32_t readAutomationUpToPos) {
	numPatchCables = 0;

	// These are for loading in old-format presets, back when only one "range adjustable cable" was allowed.
	PatchSource rangeAdjustableCableS = PatchSource::NOT_AVAILABLE;
	int32_t rangeAdjustableCableP = 255;

	char const* tagName;
	reader.match('[');
	while (reader.match('{') && *(tagName = reader.readNextTagOrAttributeName())
	       && numPatchCables < kMaxNumPatchCables) { // box and name.
		if (!strcmp(tagName, "patchCable")) {
			reader.match('{'); // inner object value.
			int32_t numCablesAtStartOfThing = numPatchCables;

			PatchSource source = PatchSource::NONE;
			ParamDescriptor destinationParamDescriptor;
			destinationParamDescriptor.setToNull();
			ClipParamValue temp_clip;
			AutoParam tempParam;
			AutoParamOwnership(tempParam).bindClipValue(&temp_clip);
			int32_t saved_clip_value = 0;
			bool has_clip_value = false;
			bool has_relative_value = false;
			Polarity polarity = Polarity::BIPOLAR;
			bool rangeAdjustable = false;
			while (*(tagName = reader.readNextTagOrAttributeName())) {
				if (!strcmp(tagName, "source")) {
					source = stringToSource(reader.readTagOrAttributeValue());
					if (source == PatchSource::AFTERTOUCH) {
						polarity = Polarity::UNIPOLAR;
					}
				}
				else if (!strcmp(tagName, "destination")) {
					destinationParamDescriptor.setToHaveParamOnly(params::fileStringToParam(
					    params::Kind::UNPATCHED_SOUND, reader.readTagOrAttributeValue(), true));
				}
				else if (!strcmp(tagName, "amount")) {
					AutoParamSetup(tempParam).readFromFile(reader, readAutomationUpToPos);
				}
				else if (strcmp(tagName, "relativeAmount") == 0) {
					has_relative_value = AutoParamSetup(tempParam).readRelativeFromFile(reader);
				}
				else if (strcmp(tagName, "clipAmount") == 0) {
					saved_clip_value = reader.readTagOrAttributeValueInt();
					has_clip_value = true;
				}
				else if (!strcmp(tagName, "rangeAdjustable")) { // Files before V3.2 had this
					rangeAdjustable = reader.readTagOrAttributeValueInt();
				}
				else if (!strcmp(tagName, "polarity")) {
					polarity = stringToPolarity(reader.readTagOrAttributeValue());
				}
				else if (!strcmp(tagName, "depthControlledBy")) {
					reader.match('[');
					while (reader.match('{') && *(tagName = reader.readNextTagOrAttributeName())
					       && numPatchCables < kMaxNumPatchCables - 1) {
						if (!strcmp(tagName, "patchCable")) {
							reader.match('{');
							PatchSource rangeSource = PatchSource::NONE;
							ClipParamValue temp_range_clip;
							AutoParam tempRangeParam;
							AutoParamOwnership(tempRangeParam).bindClipValue(&temp_range_clip);
							int32_t saved_range_clip = 0;
							bool has_range_clip = false;
							bool has_relative_range = false;
							Polarity rangePolarity = Polarity::BIPOLAR;
							while (*(tagName = reader.readNextTagOrAttributeName())) {
								if (!strcmp(tagName, "source")) {
									rangeSource = stringToSource(reader.readTagOrAttributeValue());
								}
								else if (!strcmp(tagName, "amount")) {
									AutoParamSetup(tempRangeParam).readFromFile(reader, readAutomationUpToPos);
								}
								else if (strcmp(tagName, "relativeAmount") == 0) {
									has_relative_range = AutoParamSetup(tempRangeParam).readRelativeFromFile(reader);
								}
								else if (strcmp(tagName, "clipAmount") == 0) {
									saved_range_clip = reader.readTagOrAttributeValueInt();
									has_range_clip = true;
								}
								else if (!strcmp(tagName, "polarity")) {
									rangePolarity = stringToPolarity(reader.readTagOrAttributeValue());
								}
								reader.exitTag();
							}
							reader.match('}'); // leave value
							reader.match('}'); // leave box.
							if (has_range_clip && !has_relative_range && tempRangeParam.isAutomated()) {
								AutoParamSetup(tempRangeParam).restoreClipValueFromFile(saved_range_clip);
							}
							if (rangeSource != PatchSource::NONE
							    && (has_range_clip || tempRangeParam.containsSomething(0))) {
								// Ensure no previous patch cable matches this combination
								for (int32_t c = numCablesAtStartOfThing; c < numPatchCables; c++) {
									if (patchCables[c].from == rangeSource) {
										goto doneWithThisRangeCable;
									}
								}

								// And write this range-adjusting cable's details
								patchCables[numPatchCables].from = rangeSource;
								AutoParamOwnership(patchCables[numPatchCables].param).cloneFrom(&tempRangeParam, true);
								patchCables[numPatchCables].polarity = rangePolarity;
								numPatchCables++;
							}
						} // end of patchcable
doneWithThisRangeCable:
						reader.exitTag();
					} // end of inner patchCable array

				} // end of DepthControlledBy kvp handler
				reader.match(']');
				reader.exitTag();
			}
			if (has_clip_value && !has_relative_value && tempParam.isAutomated()) {
				AutoParamSetup(tempParam).restoreClipValueFromFile(saved_clip_value);
			}
			if (source != PatchSource::NONE && !destinationParamDescriptor.isNull()
			    && (has_clip_value || tempParam.containsSomething(0))) {
				// Just make sure this cable is allowed in some capacity
				// Deactivated because maySourcePatchToParam() is a Sound function, and this probably isn't really
				// necessary anyway
				// if (maySourcePatchToParam(patchCables[numPatchCables].from, patchCables[numPatchCables].to) ==
				// PatchCableAcceptance::DISALLOWED) goto loadNextPatchCable;

				if (source == PatchSource::X
				    && destinationParamDescriptor.isSetToParamWithNoSource(
				        params::LOCAL_PITCH_ADJUST)) { // Because I briefly made this possible in a 3.2.0 alpha.
					goto abandonThisCable;
				}

				// Ensure no previous patch cable matches this combination
				for (int32_t c = 0; c < numCablesAtStartOfThing; c++) {
					if (patchCables[c].from == source
					    && patchCables[c].destinationParamDescriptor == destinationParamDescriptor) {
						goto abandonThisCable;
					}
				}

				if (rangeAdjustable) {
					rangeAdjustableCableS = source;
					rangeAdjustableCableP = destinationParamDescriptor.getJustTheParam();
				}

				// Any other cables we just found which control the range/depth of this cable - we need to write their
				// destination, because that wasn't necessarily known before.
				for (int32_t c = numCablesAtStartOfThing; c < numPatchCables; c++) {
					patchCables[c].destinationParamDescriptor = destinationParamDescriptor;
					patchCables[c].destinationParamDescriptor.addSource(source);
				}

				// And write this cable's details
				patchCables[numPatchCables].from = source;
				patchCables[numPatchCables].destinationParamDescriptor = destinationParamDescriptor;
				AutoParamOwnership(patchCables[numPatchCables].param).cloneFrom(&tempParam, true);
				patchCables[numPatchCables].polarity = polarity;
				numPatchCables++;
			}
			else {
abandonThisCable:
				// Discard any range-adjusting ones we'd just done above
				for (int32_t c = numCablesAtStartOfThing; c < numPatchCables; c++) {
					AutoParamOwnership(patchCables[c].param).deleteAutomationBasicForSetup();
				}
				numPatchCables = numCablesAtStartOfThing;
			}
		}

		reader.exitTag(nullptr, true); // exit outer patchCable element.
		reader.match('}');             // leave box.
	}
	reader.match(']');

	if (rangeAdjustableCableP != 255) {
		for (int32_t c = 0; c < numPatchCables; c++) {
			if (patchCables[c].destinationParamDescriptor.isSetToParamWithNoSource(params::PLACEHOLDER_RANGE)) {
				patchCables[c].destinationParamDescriptor.setToHaveParamAndSource(rangeAdjustableCableP,
				                                                                  rangeAdjustableCableS);
			}
		}
	}
}

void PatchCableSet::writePatchCablesToFile(Serializer& writer, bool writeAutomation) {
	if (!numPatchCables) {
		return;
	}

	// Patch cables
	writer.writeArrayStart("patchCables");
	for (int32_t c = 0; c < numPatchCables;
	     c++) { // I have a feeling this should actually only do up to "numUsablePatchCables"... otherwise we end up
		        // with like FM-related cables written to file for a subtractive preset... etc.
		if (!patchCables[c].destinationParamDescriptor.isJustAParam()) {
			continue; // If it's a depth-controlling cable, we'll deal with that separately, below.
		}

		writer.writeOpeningTagBeginning("patchCable", true);
		writer.writeAttribute("source", sourceToString(patchCables[c].from));
		writer.writeAttribute("destination",
		                      params::paramNameForFile(params::Kind::UNPATCHED_SOUND,
		                                               patchCables[c].destinationParamDescriptor.getJustTheParam()));
		writer.writeAttribute("polarity", polarityToString(patchCables[c].polarity).data());
		writer.insertCommaIfNeeded();
		writer.write("\n");
		writer.printIndents();
		writer.writeTagNameAndSeperator("amount");
		writer.write("\"");
		int32_t written = patchCables[c].param.writeToFile(writer, writeAutomation);
		if (!writeAutomation) {
			PresetSaveValues::record(this, getParamId(patchCables[c].destinationParamDescriptor, patchCables[c].from),
			                         written);
		}
		writer.write("\"");
		if (writeAutomation) {
			writer.writeAttribute("clipAmount", patchCables[c].clipValue.getValue());
			writer.insertCommaIfNeeded();
			writer.write("\n");
			writer.printIndents();
			writer.writeTagNameAndSeperator("relativeAmount");
			writer.write("\"");
			patchCables[c].param.writeRelativeToFile(writer);
			writer.write("\"");
		}

		// See if another cable(s) controls the range/depth of this cable
		ParamDescriptor paramDescriptor = patchCables[c].destinationParamDescriptor;
		paramDescriptor.addSource(patchCables[c].from);
		bool anyDepthControllingCablesFound = false;
		for (int32_t d = 0; d < numPatchCables; d++) {
			if (patchCables[d].destinationParamDescriptor == paramDescriptor) {
				if (!anyDepthControllingCablesFound) {
					anyDepthControllingCablesFound = true;
					writer.writeOpeningTagEnd();
					writer.writeArrayStart("depthControlledBy");
				}

				writer.writeOpeningTagBeginning("patchCable", true);
				writer.writeAttribute("source", sourceToString(patchCables[d].from));
				writer.writeAttribute("polarity", polarityToString(patchCables[d].polarity).data());
				writer.insertCommaIfNeeded();
				writer.write("\n");
				writer.printIndents();
				writer.writeTagNameAndSeperator("amount");
				writer.write("\"");
				int32_t written_depth = patchCables[d].param.writeToFile(writer, writeAutomation);
				if (!writeAutomation) {
					PresetSaveValues::record(this,
					                         getParamId(patchCables[d].destinationParamDescriptor, patchCables[d].from),
					                         written_depth);
				}
				writer.write("\"");
				if (writeAutomation) {
					writer.writeAttribute("clipAmount", patchCables[d].clipValue.getValue());
					writer.insertCommaIfNeeded();
					writer.write("\n");
					writer.printIndents();
					writer.writeTagNameAndSeperator("relativeAmount");
					writer.write("\"");
					patchCables[d].param.writeRelativeToFile(writer);
					writer.write("\"");
				}
				writer.closeTag(true);
			}
		}

		if (anyDepthControllingCablesFound) {
			writer.writeArrayEnding("depthControlledBy");
			writer.writeClosingTag("patchCable", true, true);
		}
		else {
			writer.closeTag(true);
		}
	}
	writer.writeArrayEnding("patchCables");
}

int32_t PatchCableSet::getParamId(ParamDescriptor destinationParamDescriptor, PatchSource s) {
	destinationParamDescriptor.addSource(s);
	return destinationParamDescriptor.data;
}

void PatchCableSet::dissectParamId(uint32_t paramId, ParamDescriptor* destinationParamDescriptor, PatchSource* s) {
	ParamDescriptor paramDescriptor;
	paramDescriptor.data = paramId;

	*destinationParamDescriptor = paramDescriptor.getDestination();
	*s = paramDescriptor.getBottomLevelSource();
}

// Watch the heck out! This might delete the PatchCable, and AutoParam, in question.
void PatchCableSet::notifyParamValueModified(ModelStackWithAutoParam const* modelStack, int32_t oldValue,
                                             int32_t newValue, bool automationChanged, bool automatedBefore,
                                             bool automatedNow) {
	ParamCollection::notifyParamValueModified(modelStack, oldValue, newValue, automationChanged, automatedBefore,
	                                          automatedNow);

	bool haveRedoneSetup = false;

	bool current_value_changed = (oldValue != newValue);

	PatchSource s = PatchSource::NOT_AVAILABLE;
	ParamDescriptor destination;
	dissectParamId(modelStack->paramId, &destination, &s);

	// Delete the patch cable if it has no automation, clip offset or baseline, since it then has no effect. Each clip
	// has its own PatchCableSet, so this deletes only this clip's cable; another clip's offset is on its own cable.
	// This is a bit "dangerous" - it will probably delete the AutoParam that called us!
	if (!modelStack->autoParam->containsSomething(0) && (getClipValueStorage(modelStack->paramId)->getOffset() == 0)
	    && (getClipValueStorage(modelStack->paramId)->getPresetValue() == 0)) {
		int32_t c = getPatchCableIndex(s, destination);
		if (c != 255) {

			// Patching may write further fields, such as the param ID, onto the stack it's given while reordering
			// cables. Work on a local copy so the caller's stack stays intact.
			auto local_stack = *modelStack;
			deletePatchCable(&local_stack, c);
			haveRedoneSetup = true;
		}
	}

	if (current_value_changed
	    && (!modelStack->timelineCounterIsSet()
	        || static_cast<Clip*>(modelStack->getTimelineCounter())->isActiveOnOutput())) {
		int32_t p =
		    destination.getJustTheParam(); // Yes also do it if we've altered the "range" of a cable to p.... Although,
		                                   // would the call below actually cause all of that to get recalculated?
		static_cast<Sound*>(modelStack->modControllable)
		    ->recalculatePatchingToParam(p, static_cast<ParamManagerForTimeline*>(modelStack->paramManager));
	}

	if (!haveRedoneSetup && automatedBefore != automatedNow) {
		PatchSource s;
		ParamDescriptor destinationParamDescriptor;
		dissectParamId(modelStack->paramId, &destinationParamDescriptor, &s);
		int32_t c = getPatchCableIndex(s, destinationParamDescriptor);

		if (automatedNow) {
			flagCable(modelStack->summary->whichParamsAreAutomated, c);
		}
		else {
			unflagCable(modelStack->summary->whichParamsAreAutomated, c);
			unflagCable(modelStack->summary->whichParamsAreInterpolating, c);
		}
	}

	AudioEngine::mustUpdateReverbParamsBeforeNextRender = true; // Surely this could be more targeted?
}

void PatchCableSet::remotelySwapParamState(AutoParamState* state, ModelStackWithParamId* modelStack) {
	PatchSource s;
	ParamDescriptor destinationParamDescriptor;
	dissectParamId(modelStack->paramId, &destinationParamDescriptor, &s);

	int32_t c = getPatchCableIndex(s, destinationParamDescriptor, modelStack, true);
	if (c == 255) {
		return;
	}
	AutoParam* param = &patchCables[c].param;

	ModelStackWithAutoParam* modelStackWithParam = modelStack->addAutoParam(param);

	AutoParamOwnership(*param).swapState(state, modelStackWithParam);
}

void PatchCableSet::deleteAllAutomation(Action* action, ModelStackWithParamCollection* modelStack) {
	// Deletion can remove a zero-strength route and reorder the array. Snapshot
	// IDs first, then resolve each route again before sending its notification.
	std::array<int32_t, kMaxNumPatchCables> ids_storage{};
	int32_t* ids = ids_storage.data();
	int32_t count = 0;
	for (int32_t c = 0; c < numPatchCables; ++c) {
		if (patchCables[c].param.isAutomated()) {
			ids[count++] = getParamId(patchCables[c].destinationParamDescriptor, patchCables[c].from);
		}
	}
	for (int32_t i = 0; i < count; ++i) {
		auto* param = getParam(ids[i]);
		if (param != nullptr) {
			param->automation().erase(action, modelStack->addAutoParam(ids[i], param));
		}
	}
	modelStack->summary->resetAutomationRecord(kNumUnsignedIntegersToRepPatchCables - 1);
	modelStack->summary->resetInterpolationRecord(kNumUnsignedIntegersToRepPatchCables - 1);
}

void PatchCableSet::nudgeNonInterpolatingNodesAtPos(int32_t pos, int32_t offset, int32_t lengthBeforeLoop,
                                                    Action* action, ModelStackWithParamCollection* modelStack) {

	bool anyStoppedBeingAutomated = false;

	FOR_EACH_FLAGGED_PARAM(modelStack->summary->whichParamsAreAutomated)

	int32_t paramId = getParamId(patchCables[c].destinationParamDescriptor, patchCables[c].from);
	AutoParam* param = &patchCables[c].param;
	ModelStackWithAutoParam* modelStackWithParam = modelStack->addAutoParam(paramId, param);

	param->automation().nudgeNonInterpolatingNodesAtPos(pos, offset, lengthBeforeLoop, action, modelStackWithParam);

	if (!param->hasInterpolationIncrement(shouldInterpolateWithFloat(modelStackWithParam))) {
		unflagCable(modelStack->summary->whichParamsAreInterpolating, c);

		bool stillAutomated = param->isAutomated();
		if (!stillAutomated) {
			anyStoppedBeingAutomated = true;
			unflagCable(modelStack->summary->whichParamsAreAutomated, c);
		}
	}

	FOR_EACH_PARAM_END

	if (anyStoppedBeingAutomated) {
		// In case the absence of automation here, presumably in conjunction with a value of 0, means this Cable is now
		// inconsequential and can be deleted.
		setupPatching(modelStack);
	}
}

int32_t PatchCableSet::paramValueToKnobPos(int32_t paramValue, ModelStackWithAutoParam* modelStack) {
	return (paramValue >> 23) - 64;
}

int32_t PatchCableSet::knobPosToParamValue(int32_t knobPos, ModelStackWithAutoParam* modelStack) {
	int32_t paramValue = 1073741824;
	if (knobPos < 64) {
		paramValue = (knobPos + 64) << 23;
	}
	return paramValue;
}

void PatchCableSet::notifyPingpongOccurred(ModelStackWithParamCollection* modelStack) {

	ParamCollection::notifyPingpongOccurred(modelStack);

	FOR_EACH_FLAGGED_PARAM(modelStack->summary->whichParamsAreInterpolating)
	int32_t paramId = getParamId(patchCables[c].destinationParamDescriptor, patchCables[c].from);
	AutoParamPlayback(patchCables[c].param)
	    .notifyPingpongOccurred(shouldInterpolateWithFloat(modelStack->addParamId(paramId)));
	FOR_EACH_PARAM_END
}

void PatchCableSet::grabVelocityToLevelFromMIDIInput(LearnedMIDI* midiInput) {
	if (midiInput->containsSomething() && midiInput->cable) {
		MIDICable* cable = midiInput->cable;
		if (cable->hasDefaultVelocityToLevelSet()) {

			grabVelocityToLevelFromMIDICable(*cable);
		}
	}
}

void PatchCableSet::grabVelocityToLevelFromMIDICable(MIDICable& cable) {

	PatchCable* patchCable = getPatchCableFromVelocityToLevel();
	if (!patchCable) {
		return;
	}

	AutoParamSetup(patchCable->param).setCurrentValueBasicForSetup(cable.defaultVelocityToLevel);
}

PatchCable* PatchCableSet::getPatchCableFromVelocityToLevel() {
	ParamDescriptor paramDescriptor;
	paramDescriptor.setToHaveParamOnly(params::LOCAL_VOLUME);

	int32_t i = getPatchCableIndex(
	    PatchSource::VELOCITY, paramDescriptor, nullptr,
	    true); // Uh... ok this could create a cable but won't setupPatching() for it... was that intentional?
	if (i == 255) {
		return nullptr;
	}
	return &patchCables[i];
}

PLACE_SDRAM_TEXT void PatchCableSet::bindPresetValues(const PatchCablePresetValues* values) {
	presetValues_ = values;
	for (int32_t c = 0; c < numPatchCables; ++c) {
		auto& cable = patchCables[c];
		cable.clipValue.bindPreset(
		    values != nullptr ? values->find(getParamId(cable.destinationParamDescriptor, cable.from)) : nullptr);
	}
}

ClipParamValue* PatchCableSet::getClipValueStorage(int32_t paramId) {
	PatchSource source = PatchSource::NOT_AVAILABLE;
	ParamDescriptor destination;
	dissectParamId(paramId, &destination, &source);
	int32_t c = getPatchCableIndex(source, destination);
	return c == 255 ? nullptr : &patchCables[c].clipValue;
}

int32_t PatchCableSet::getValueForControl(int32_t paramId, ModelStackWithThreeMainThings const* modelStack) {
	using namespace deluge::modulation::params;
	auto layer = controlLayer(Kind::PATCH_CABLE, true, controlsEditClipValue(modelStack),
	                          getLinkedOutput(modelStack) != nullptr);
	int32_t baseline = presetValues_ != nullptr ? *presetValues_->find(paramId) : 0;
	auto* automation = layer == ControlLayer::LIVE ? getParam(paramId) : nullptr;
	// A layered value can exceed the editable range, e.g. after a shared baseline change. Controls read the
	// strength rendering uses; the stored layers keep any overshoot.
	return std::clamp(readControlValue(layer, getClipValueStorage(paramId),
	                                   automation != nullptr ? &automation->data() : nullptr, baseline),
	                  -PatchCable::kMaxStrength, PatchCable::kMaxStrength);
}

AutoParam* PatchCableSet::getParam(int32_t paramId) {
	PatchSource source = PatchSource::NOT_AVAILABLE;
	ParamDescriptor destination;
	dissectParamId(paramId, &destination, &source);
	int32_t c = getPatchCableIndex(source, destination);
	return c == 255 ? nullptr : &patchCables[c].param;
}

void PatchCableSet::detachPresetSlot(const int32_t* slot) {
	for (uint32_t c = 0; c < numPatchCables; ++c) {
		patchCables[c].clipValue.detachFromPreset(slot);
	}
}
