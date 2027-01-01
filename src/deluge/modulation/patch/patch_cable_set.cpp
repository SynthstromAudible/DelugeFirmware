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
#include "hid/display/display.h"
#include "io/midi/midi_device.h"
#include "memory/general_memory_allocator.h"
#include "model/action/action_logger.h"
#include "model/clip/instrument_clip.h"
#include "model/model_stack.h"
#include "modulation/automation/auto_param_snapshot.h"
#include "modulation/params/param_control_value.h"
#include "modulation/params/patch_cable_preset_values.h"
#include "modulation/patch/patch_cable.h"
#include "modulation/patch/unipolar_cable.h"
#include "playback/mode/playback_mode.h"
#include "playback/playback_handler.h"
#include "processing/engines/audio_engine.h"
#include "processing/sound/sound.h"
#include "storage/preset_save_values.h"
#include "storage/storage_manager.h"
#include "util/algorithm/quick_sorter.h"
#include "util/containers.h"
#include "util/d_stringbuf.h"
#include "util/misc.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <span>
#include <string.h>
#include <utility>

namespace params = deluge::modulation::params;
namespace unipolar = deluge::modulation::unipolar;
namespace warble = deluge::modulation::warble;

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

static_assert(params::kNumParams <= kMaxNumUnsignedIntegerstoRepAllParams * 32, "patchedParams_ has a bit for each");

inline void PatchCableSet::freeDestinationMemory(bool destructing) {
	for (uint32_t& word : patchedParams_)
		word = 0;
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

void PatchCableSet::storeHeldRamps() {
	for (auto& cable : patchCables) {
		cable.param.storeHeldRamp();
	}
}

PLACE_SDRAM_TEXT void PatchCableSet::swapCables(int32_t c1, int32_t c2) {
	// Ramps are held by cable index.
	patchCables[c1].param.storeHeldRamp();
	patchCables[c2].param.storeHeldRamp();
	char temp[sizeof(PatchCable)];

	memcpy(&temp, &patchCables[c1], sizeof(PatchCable));
	memcpy(&patchCables[c1], &patchCables[c2], sizeof(PatchCable));
	memcpy(&patchCables[c2], &temp, sizeof(PatchCable));
	patchCables[c1].param.rebindClipValueAfterMove(&patchCables[c1].clipValue);
	patchCables[c2].param.rebindClipValueAfterMove(&patchCables[c2].clipValue);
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

void PatchCableSet::clipValueChanged(ModelStackWithAutoParam const* modelStack) {
	modelStack->autoParam->clipValueChangedLocally(resolvedValueSlot(modelStack->paramId));
}

int32_t* PatchCableSet::resolvedValueSlot(int32_t paramId) {
	PatchSource source = PatchSource::NOT_AVAILABLE;
	ParamDescriptor destination;
	dissectParamId(paramId, &destination, &source);
	uint8_t c = getPatchCableIndex(source, destination);
	return (c < kMaxNumPatchCables) ? &resolvedStrengths_.at(c) : nullptr;
}

void PatchCableSet::refreshResolved() const {
	uint32_t additive_unipolar = 0;
	uint32_t depth_controlled = 0;
	uint64_t additive_unipolar_params = 0;
	// The set's cables only: a slot past them holds nothing rendering reads.
	for (int32_t c = 0; std::cmp_less(c, numPatchCables); ++c) {
		PatchCable const& cable = patchCables[c];
		resolvedStrengths_[c] = cable.param.getValueForRender();
		resolvedRoutes_[c] = {
		    .source = cable.from, .form = cable.sourceForm(), .rangeSlot = cable.rangeSlot, .unused = 0};
		additive_unipolar |= static_cast<uint32_t>(cable.isAdditiveUnipolar()) << c;
		depth_controlled |= static_cast<uint32_t>(cable.rangeSlot != kNeutralRangeSlot) << c;
		const ParamDescriptor destination = cable.destinationParamDescriptor;
		if (cable.isAdditiveUnipolar() && destination.isJustAParam() && !destination.isNull()) {
			additive_unipolar_params |= uint64_t{1} << destination.getJustTheParam();
		}
	}
	resolvedAdditiveUnipolar_ = additive_unipolar;
	resolvedDepthControlled_ = depth_controlled;
	resolvedAdditiveUnipolarParams_ = additive_unipolar_params;
	resolvedVersion_ = parameter_value_epoch;
#ifdef PARAMETER_RESOLVED_VERIFY
	parameterVerifyRefreshes = parameterVerifyRefreshes + 1;
#endif
}

namespace {
// Destination tables of the max size we might need, or none if there isn't memory for both.
bool allocateDestinations(std::array<Destination*, 2>& tables) {
	for (auto& table : tables) {
		table = static_cast<Destination*>(
		    GeneralMemoryAllocator::get().allocMaxSpeed(sizeof(Destination) * (kMaxNumPatchCables + 1)));
		if (table == nullptr) {
			for (auto* allocated : tables) {
				if (allocated != nullptr) {
					delugeDealloc(allocated);
				}
			}
			tables = {};
			return false;
		}
	}
	return true;
}
} // namespace

PatchingReservation::PatchingReservation() : previous_(active), serial_(next_serial++) {
	active = this;
}

PatchingReservation::~PatchingReservation() {
	for (auto& entry : std::span(entries_, count_)) {
		if (entry.installed) {
			entry.set->fitReservedDestinations();
		}
		else {
			for (auto* table : entry.tables) {
				delugeDealloc(table);
			}
		}
	}
	if (entries_ != nullptr) {
		delugeDealloc(entries_);
	}
	active = previous_;
}

bool PatchingReservation::add(PatchCableSet* set) {
	if (find(set) != nullptr) {
		return true;
	}
	if (count_ == capacity_) {
		int32_t capacity = std::max(8_i32, capacity_ * 2);
		auto* grown = static_cast<Entry*>(GeneralMemoryAllocator::get().allocLowSpeed(sizeof(Entry) * capacity));
		if (grown == nullptr) {
			return false;
		}
		std::copy_n(entries_, count_, grown);
		if (entries_ != nullptr) {
			delugeDealloc(entries_);
		}
		entries_ = grown;
		capacity_ = capacity;
	}
	std::array<Destination*, 2> tables{};
	if (!allocateDestinations(tables)) {
		return false;
	}
	entries_[count_++] = {.set = set, .tables = tables, .installed = false, .routes = 0};
	return true;
}

Error PatchingReservation::addRoute(PatchCableSet* set) {
	Entry const* reserved = find(set);
	if (set->numPatchCables + (reserved != nullptr ? reserved->routes : 0) >= kMaxNumPatchCables) {
		return Error::TOO_MANY_PATCH_CABLES;
	}
	if (!add(set)) {
		return Error::INSUFFICIENT_RAM;
	}
	++find(set)->routes;
	return Error::NONE;
}

bool PatchingReservation::removeRoute(PatchCableSet* set) {
	if (!add(set)) {
		return false;
	}
	--find(set)->routes;
	return true;
}

PatchingReservation::Entry* PatchingReservation::find(const PatchCableSet* set) {
	for (PatchingReservation* reservation = active; reservation != nullptr; reservation = reservation->previous_) {
		for (auto& entry : std::span(reservation->entries_, reservation->count_)) {
			if (entry.set == set) {
				return &entry;
			}
		}
	}
	return nullptr;
}

void PatchCableSet::fitReservedDestinations() {
	for (auto& table : destinations) {
		if (table == nullptr) {
			continue;
		}
		int32_t count = 0;
		while (table[count].sources != 0) {
			++count;
		}
		if (count == 0) {
			delugeDealloc(table);
			table = nullptr;
		}
		else if (count < kMaxNumPatchCables) {
			GeneralMemoryAllocator::get().shortenRight(table, sizeof(Destination) * (count + 1));
		}
	}
}

namespace {
// Cables patching can't use now, e.g. controlling the depth of a route a linked clear removed, aren't flagged as
// automated, but keep their curves for when they're usable again. An edit of the clip's timeline changes theirs too.
// One an edit flagged since, e.g. undoing the deletion of its automation, the flagged pass visits instead.
template <typename Visit>
void forEachDormantCurve(PatchCableSet& cables, uint32_t const* automated, Visit const& visit) {
	for (int32_t c = cables.numUsablePatchCables; std::cmp_less(c, cables.numPatchCables); ++c) {
		bool flagged = (automated[c >> 5] & (uint32_t{1} << (c & 31))) != 0;
		if (!flagged && cables.patchCables[c].param.isAutomated()) {
			visit(c);
		}
	}
}
} // namespace

std::optional<Polarity> PatchCableSet::routePolarity(int32_t paramId) {
	PatchSource source = PatchSource::NOT_AVAILABLE;
	ParamDescriptor destination;
	dissectParamId(paramId, &destination, &source);
	uint8_t c = getPatchCableIndex(source, destination);
	return c != 255 ? std::optional(patchCables[c].polarity) : std::nullopt;
}

PLACE_SDRAM_TEXT bool PatchCableSet::setupPatching(ModelStackWithParamCollection const* modelStack,
                                                   bool keepPatchingOnFailure) {
	std::array<Destination*, 2> tables{};
	// A reserved set takes its reserved tables, then rebuilds into them in place.
	PatchingReservation::Entry* reserved = PatchingReservation::find(this);
	bool in_place = reserved != nullptr && reserved->installed;
	if (reserved != nullptr && !reserved->installed) {
		tables = reserved->tables;
		reserved->installed = true;
	}
	// Allocated first, so failing changes nothing; only valid while the usable cables keep their places.
	else if (!in_place && keepPatchingOnFailure && !allocateDestinations(tables)) {
		return false;
	}
	// The routes whose automation playback follows, by ID, as the cables move below.
	std::array<int32_t, kMaxNumPatchCables> playing{};
	int32_t num_playing = 0;
	for (int32_t c = 0; std::cmp_less(c, numPatchCables); ++c) {
		if ((modelStack->summary->whichParamsAreAutomated[c >> 5] & (uint32_t{1} << (c & 31))) != 0) {
			playing.at(num_playing++) = getParamId(patchCables[c].destinationParamDescriptor, patchCables[c].from);
		}
	}
	// Cables may have been added, moved or removed directly. Ramps are held by cable index.
	storeHeldRamps();
	parameterValuesChanged();
	if (presetValues_ != nullptr) {
		bindPresetValues(presetValues_);
	}

	if (in_place) {
		tables = {destinations[GLOBALITY_LOCAL], destinations[GLOBALITY_GLOBAL]};
	}
	else {
		// Deallocate any old memory
		freeDestinationMemory(false);
		if (reserved == nullptr && !keepPatchingOnFailure && !allocateDestinations(tables)) {
			return false;
		}
	}
	destinations[GLOBALITY_LOCAL] = tables[GLOBALITY_LOCAL];
	destinations[GLOBALITY_GLOBAL] = tables[GLOBALITY_GLOBAL];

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
		patchCables[c].rangeSlot = kNeutralRangeSlot;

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
	for (uint32_t& word : patchedParams_)
		word = 0;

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
		if (destinationParamDescriptor.isJustAParam()) {
			// The capacity guard keeps a descriptor carrying an out-of-range id (a placeholder or unpatched one)
			// from writing past the bitset; real params are always within kNumParams <= capacity.
			if (p < kMaxNumUnsignedIntegerstoRepAllParams * 32) {
				patchedParams_[p >> 5] |= uint32_t{1} << (p & 31);
			}
		}
		numDestinations[globality]++;
	}

	// Finish stuff up, for each globality
	for (int32_t globality = 0; globality < 2; globality++) {

		// A reserved set keeps its full-size tables, empty or not, until the reservation ends.
		if (reserved != nullptr) {
			destinations[globality][numDestinations[globality]].sources = 0;
			destinations[globality][numDestinations[globality]].destinationParamDescriptor.setToNull();
			if (numDestinations[globality] == 0) {
				continue;
			}
		}

		// If no Destinations here at all, free memory
		if (!numDestinations[globality]) {
			delugeDealloc(destinations[globality]);
			destinations[globality] = nullptr;
		}

		// Otherwise...
		else {

			// Probably shorten memory, from max size which we allocated
			if (reserved == nullptr && numDestinations[globality] < kMaxNumPatchCables) {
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
					patchCables[c].rangeSlot = kNeutralRangeSlot + 1 + i;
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

				i++;
			}

			// And, any time that param recomputes, whichever of its cables' sources changed, we need to also recompute
			// the range, as the values are shared: another voice or sound may have written its own there since. Done
			// once the params' sources are complete, as several ranges can lead to one param.
			// TODO: if we ever wanted to allow another level of range-adjustment, this would probably need expanding.
			Destination* const firstParamDestination = destination;
			for (destination = destinations[globality]; destination < firstParamDestination; destination++) {
				ParamDescriptor cableDestination = destination->destinationParamDescriptor.getDestination();
				for (Destination* target = firstParamDestination; target->sources != 0; target++) {
					if (target->destinationParamDescriptor == cableDestination) {
						destination->sources |= target->sources;
						break;
					}
				}
			}
		}
	}

	// The routes rendering uses follow the new order, even if something read them while it was changing
	resolvedVersion_ = 0;

	// Also, as we've just re-arranged patched cables, we need to check again whether any have interpolation active, or
	// are even automated.
	modelStack->summary->resetAutomationRecord(kNumUnsignedIntegersToRepPatchCables - 1);
	modelStack->summary->resetInterpolationRecord(kNumUnsignedIntegersToRepPatchCables - 1);

	bool newly_playing = false;
	TimelineCounter* timeline = modelStack->getTimelineCounterAllowNull();
	bool following = timeline != nullptr && playbackHandler.isEitherClockActive() && timeline->isPlayingAutomationNow();
	for (int32_t c = 0; c < numUsablePatchCables; c++) {

		if (patchCables[c].param.isAutomated()) {
			flagCable(modelStack->summary->whichParamsAreAutomated, c);
			prepareRampSteps(kMaxNumPatchCables);

			int32_t param_id = getParamId(patchCables[c].destinationParamDescriptor, patchCables[c].from);
			bool starts_playing = std::ranges::find(std::span(playing).first(num_playing), param_id)
			                      == std::span(playing).first(num_playing).end();
			newly_playing = newly_playing || starts_playing;
			if (starts_playing && following) {
				// Its curve may have passed nodes while playback wasn't following it, so take it up from where
				// playback is now, as starting playback does: possibly past the last event the clip processed.
				ParameterPlaybackScope scope(patchCables[c].param.data(), &resolvedStrengths_.at(c));
				patchCables[c].param.setPlayPos(modelStack->getLivePos(),
				                                modelStack->addAutoParam(param_id, &patchCables[c].param),
				                                modelStack->isCurrentlyPlayingReversed());
			}
			if (patchCables[c].param.hasInterpolationIncrement(
			        shouldInterpolateWithFloat(modelStack->addParamId(param_id)))) {
				flagCable(modelStack->summary->whichParamsAreInterpolating, c);
			}
		}
	}
	// Curves of cables patching can't use now aren't played, but edits of the clip's timeline still visit them.
	bool dormant = false;
	forEachDormantCurve(*this, modelStack->summary->whichParamsAreAutomated, [&](int32_t) { dormant = true; });
	modelStack->summary->whichParamsAreAutomated[kDormantCurvesWord] = static_cast<uint32_t>(dormant);
	// Automation playback wasn't following, e.g. of a route controlling the depth of one restored: its next node may
	// come before the event playback expects next.
	if (newly_playing) {
		ticksTilNextEvent = 0;
		modelStack->paramManager->expectAutomationEvent(modelStack);
	}
	return true;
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
		// A route a clip creates plays nothing until edited, as the clip without it did, unless Track Link has the
		// clip's routes follow the shared baselines.
		int32_t initial = 0;
		if (presetValues_ != nullptr && modelStack != nullptr && modelStack->timelineCounterIsSet()
		    && modelStack->getTimelineCounter() != modelStack->song
		    && static_cast<Clip*>(modelStack->getTimelineCounter())->output->isTrackLinked()) {
			initial = *presetValues_->find(getParamId(destinationParamDescriptor, from));
		}
		patchCables[c].initAmount(initial);
		patchCables[c].from = from;
		patchCables[c].destinationParamDescriptor = destinationParamDescriptor;
		patchCables[c].setDefaultPolarity();
		// Re-setup the patching, to place this cable where it needs to be. The new cable is past the usable ones,
		// so without memory for that, the patching stays as it was and the cable goes again.
		if (modelStack != nullptr && !setupPatching(modelStack, true)) {
			numPatchCables--;
			return 255;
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

PLACE_SDRAM_TEXT bool PatchCableSet::deleteRoute(ModelStackWithParamCollection const* modelStack, int32_t paramId) {
	PatchSource source = PatchSource::NOT_AVAILABLE;
	ParamDescriptor destination;
	dissectParamId(paramId, &destination, &source);
	uint8_t c = getPatchCableIndex(source, destination);
	if (c == 255) {
		return true;
	}
	// Patching writes further fields, such as a param ID, onto the stack it's given, so give it a full-sized copy.
	std::array<char, MODEL_STACK_MAX_SIZE> memory{};
	copyModelStack(memory.data(), modelStack, sizeof(ModelStackWithParamCollection));
	// NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
	if (!deletePatchCable(reinterpret_cast<ModelStackWithParamCollection*>(memory.data()), c)) {
		return false;
	}
	if (!modelStack->timelineCounterIsSet()
	    || static_cast<Clip*>(modelStack->getTimelineCounter())->isActiveOnOutput()) {
		static_cast<Sound*>(modelStack->modControllable)
		    ->recalculatePatchingToParam(destination.getJustTheParam(),
		                                 static_cast<ParamManagerForTimeline*>(modelStack->paramManager));
	}
	return true;
}

PLACE_SDRAM_TEXT bool PatchCableSet::deletePatchCable(ModelStackWithParamCollection const* modelStack, uint8_t c) {
	if (c >= numPatchCables) {
		return true; // Could probably happen. (Still?)
	}
	// Rebuilding the patching finds the deleted cable among the unusable ones, so it mustn't fail midway.
	PatchingReservation reservation;
	if (!reservation.add(this)) {
		return false;
	}
	// Ramps are held by cable index.
	storeHeldRamps();
	patchCables[c].param.deleteAutomationBasicForSetup(); // No need to record what's happening - we kind of know that
	                                                      // there's no automation left anyway...
	patchCables[c].makeUnusable();
	setupPatching(modelStack);

	// The to-be-deleted cable now exists in the "unusable" section of the list of cables. Find it
	for (int32_t c = numUsablePatchCables; c < numPatchCables - 1; c++) {
		if (patchCables[c].destinationParamDescriptor.isNull()) {
			memcpy(&patchCables[c], &patchCables[numPatchCables - 1], sizeof(PatchCable));
			patchCables[c].param.rebindClipValueAfterMove(&patchCables[c].clipValue);
			// The moved cable's automation now belongs to slot c - don't let the old slot free it too
			patchCables[numPatchCables - 1].param.forgetNodes();
			break;
		}
	}
	numPatchCables--;
	// The slot now past the end still holds the deleted cable, or a copy of the one moved out of it, whose clip value
	// points at a baseline its output can free.
	patchCables[numPatchCables].clipValue = ClipParamValue{};
	return true;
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

namespace {
bool isLinearParam(int32_t p) {
	return p < params::FIRST_LOCAL__HYBRID || (p >= params::FIRST_GLOBAL && p < params::FIRST_GLOBAL_HYBRID);
}

void copyNodes(AutoParam& param, deluge::vector<unipolar::Node>& out) {
	out.clear();
	for (int32_t i = 0; i < param.nodeCount(); i++) {
		const ParamNode* node = param.nodeAt(i);
		out.push_back({node->pos, param.getNodeValue(node), node->interpolated});
	}
}
} // namespace

namespace {
double legacyExpFactorForParam(int32_t p) {
	bool doubled = p == params::LOCAL_OSC_A_WAVE_INDEX || p == params::LOCAL_OSC_B_WAVE_INDEX;
	return unipolar::legacyExpFactor(paramRanges[p], doubled, hasSquaredCableStrength(p));
}
} // namespace

int32_t PatchCableSet::convertLegacyUnipolarAmount(int32_t p, int32_t amount, int32_t knobValue) {
	if (isLinearParam(p)) {
		return unipolar::legacyLinearAmount(amount, knobValue, paramRanges[p]);
	}
	return static_cast<int32_t>(std::lround(amount * legacyExpFactorForParam(p)));
}

void PatchCableSet::markUnipolarAsLegacy(int32_t firstCable) {
	for (int32_t c = firstCable; c < numPatchCables; c++) {
		if (patchCables[c].polarity == Polarity::UNIPOLAR) {
			patchCables[c].polarity = Polarity::UNIPOLAR_LEGACY;
		}
	}
}

void PatchCableSet::convertLegacyUnipolarCables(ParamManager& paramManager, int32_t effectiveLength) {
	if (effectiveLength <= 0) {
		effectiveLength = kMaxSequenceLength;
	}
	for (int32_t c = 0; c < numPatchCables; c++) {
		PatchCable& cable = patchCables[c];
		if (cable.polarity != Polarity::UNIPOLAR_LEGACY) {
			continue;
		}
		cable.polarity = Polarity::UNIPOLAR;

		// Cables controlling another cable's depth keep their maths, and X and Y ignore polarity
		if (!cable.destinationParamDescriptor.isJustAParam() || !cable.isAdditiveUnipolar()) {
			continue;
		}
		int32_t p = cable.destinationParamDescriptor.getJustTheParam();
		if (p >= params::kNumParams) { // not a patched param: nothing to convert against
			continue;
		}
		int32_t range = paramRanges[p];
		AutoParam& amount = cable.param;

		AutoParam& knob = paramManager.getPatchedParamSet()->params[p];
		if (!isLinearParam(p) || !knob.isAutomated()) {
			// A fixed factor, so the automation scales node by node
			int32_t knobValue = knob.getCurrentValue();
			amount.setCurrentValueBasicForSetup(convertLegacyUnipolarAmount(p, amount.getCurrentValue(), knobValue));
			// Nodes hold offsets from the clip value, so each is rewritten whole, at its position
			for (int32_t i = 0; i < amount.nodeCount(); i++) {
				const ParamNode* node = amount.nodeAt(i);
				amount.setNodeAtPos(node->pos, convertLegacyUnipolarAmount(p, amount.getNodeValue(node), knobValue),
				                    node->interpolated);
			}
			continue;
		}

		// The new amount follows the knob, so it gets automation wherever either has nodes
		deluge::vector<unipolar::Node> knobNodes;
		deluge::vector<unipolar::Node> amountNodes;
		copyNodes(knob, knobNodes);
		copyNodes(amount, amountNodes);
		int32_t knobConst = knob.getCurrentValue();
		int32_t amountConst = amount.getCurrentValue();
		amount.deleteAutomationBasicForSetup();
		unipolar::remapLegacyLinearAutomation(
		    knobNodes, knobConst, amountNodes, amountConst, range, effectiveLength,
		    [&](int32_t pos, int32_t value, bool interpolated) { amount.setNodeAtPos(pos, value, interpolated); });
		amount.setCurrentValueBasicForSetup(
		    unipolar::legacyLinearAmount(unipolar::valueAt(amountNodes, amountConst, 0, effectiveLength),
		                                 unipolar::valueAt(knobNodes, knobConst, 0, effectiveLength), range));
	}
}

namespace {
/// Whether a cable's destination has a knob which can make up for a change to the cable's centre. Another cable's depth
/// has none. LOCAL_VOLUME's value isn't saved, and setupPatching() resets a pitch param's to 0 unless a knob is learned
/// to it.
PLACE_SDRAM_TEXT bool hasKnob(ParamDescriptor destination) {
	int32_t p = destination.getJustTheParam();
	return destination.isJustAParam() && p < params::kNumParams && p != params::LOCAL_VOLUME
	       && (!hasSquaredCableStrength(p) || p == params::GLOBAL_DELAY_RATE);
}

/// Whether another cable controls this one's depth. One at 0 does nothing.
PLACE_SDRAM_TEXT bool depthIsControlled(PatchCableSet& set, PatchCable const& cable) {
	ParamDescriptor depth = cable.destinationParamDescriptor;
	depth.addSource(cable.from);
	for (int32_t c = 0; c < set.numPatchCables; c++) {
		PatchCable& other = set.patchCables[c];
		if (other.destinationParamDescriptor == depth && other.param.containsSomething(0)) {
			return true;
		}
	}
	return false;
}
} // namespace

PLACE_SDRAM_TEXT warble::Rescaled PatchCableSet::rescaledWarbleDepth(ParamDescriptor destination, Polarity polarity,
                                                                     int32_t amount, double scale) {
	bool isUnipolar = polarity == Polarity::UNIPOLAR;
	if (isUnipolar && !hasKnob(destination)) {
		return {amount, 0};
	}
	bool squared = destination.isJustAParam() && hasSquaredCableStrength(destination.getJustTheParam());
	return warble::rescale(amount, scale, squared, isUnipolar);
}

PLACE_SDRAM_TEXT void PatchCableSet::scaleWarbleDepths(PatchSource source, double scale, ParamManager& paramManager,
                                                       int32_t effectiveLength) {
	if (effectiveLength <= 0) {
		effectiveLength = kMaxSequenceLength;
	}
	for (int32_t c = 0; c < numPatchCables; c++) {
		PatchCable& cable = patchCables[c];
		if (cable.from != source || (cable.polarity == Polarity::UNIPOLAR && depthIsControlled(*this, cable))) {
			continue;
		}
		ParamDescriptor destination = cable.destinationParamDescriptor;
		auto rescaled = [&](int32_t amount) { return rescaledWarbleDepth(destination, cable.polarity, amount, scale); };

		// Nodes hold offsets from the clip value, so everything is read before any of it is written
		AutoParam& depth = cable.param;
		deluge::vector<unipolar::Node> depthNodes;
		copyNodes(depth, depthNodes);
		int32_t depthCurrent = depth.getCurrentValue();
		int32_t depthClip = depth.getClipValue();
		depth.setClipValueKeepingCurve(rescaled(depthClip).amount);
		depth.setCurrentValueBasicForSetup(rescaled(depthCurrent).amount);
		for (unipolar::Node const& node : depthNodes) {
			depth.setNodeAtPos(node.pos, rescaled(node.value).amount, node.interpolated);
		}

		if (cable.polarity != Polarity::UNIPOLAR || !hasKnob(destination)) {
			continue;
		}
		int32_t p = destination.getJustTheParam();
		PatchedParamSet& patched = *paramManager.getPatchedParamSet();
		AutoParam& knob = patched.params[p];
		if (depthNodes.empty()) {
			knob.shiftValues(rescaled(depthCurrent).knobShift);
			continue;
		}

		// The shift follows the depth, so the knob gets automation wherever either has nodes
		deluge::vector<unipolar::Node> knobNodes;
		copyNodes(knob, knobNodes);
		int32_t knobCurrent = knob.getCurrentValue();
		auto shifted = [&](int32_t knobValue, int32_t depthValue) {
			return ClipParamValue::resolve(int64_t{knobValue} + rescaled(depthValue).knobShift);
		};
		auto setNode = [&](int32_t pos) {
			knob.setNodeAtPos(pos,
			                  shifted(unipolar::valueAt(knobNodes, knobCurrent, pos, effectiveLength),
			                          unipolar::valueAt(depthNodes, depthCurrent, pos, effectiveLength)),
			                  unipolar::interpolatedAt(knobNodes, depthNodes, pos));
		};
		knob.setClipValueKeepingCurve(shifted(knob.getClipValue(), depthClip));
		for (unipolar::Node const& node : knobNodes) {
			setNode(node.pos);
		}
		for (unipolar::Node const& node : depthNodes) {
			setNode(node.pos);
		}
		// Only now: without nodes, this would set the clip value
		if (knob.isAutomated()) {
			knob.setCurrentValueBasicForSetup(shifted(knobCurrent, depthCurrent));
			patched.paramHasAutomationNow(paramManager.getPatchedParamSetSummary(), p);
		}
	}
}

int32_t PatchCableSet::getModifiedPatchCableAmount(int32_t c, int32_t p) const {
	int32_t amount = getStrengthForRender(c);
	return hasSquaredCableStrength(p) ? squaredCableStrength(amount, p, patchCables[c].from) : amount;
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
	// Never allocates; may be null, which plays ramps from their curves, slightly slower (see allocatedRampSteps()).
	int32_t* ramps = allocatedRampSteps();

	FOR_EACH_FLAGGED_PARAM(modelStack->summary->whichParamsAreInterpolating)

	AutoParam* param = &patchCables[c].param;
	int32_t paramId = getParamId(patchCables[c].destinationParamDescriptor, patchCables[c].from);

	ModelStackWithAutoParam* modelStackWithAutoParam = modelStack->addAutoParam(paramId, param);

	AutomationStep step;
	bool should_notify = param->tickSamples(numSamples, inverse, shouldInterpolateWithFloat(modelStackWithAutoParam),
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
		param->setPlayPos(pos, modelStackWithAutoParam, reversed);
	}

	FOR_EACH_PARAM_END

	ParamCollection::setPlayPos(pos, modelStack, reversed);
}

void PatchCableSet::playbackHasEnded(ModelStackWithParamCollection* modelStack) {

	FOR_EACH_FLAGGED_PARAM(modelStack->summary->whichParamsAreInterpolating)

	patchCables[c].param.resetInterpolationIncrement();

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
		should_notify = param->grabValueFromPos(pos, modelStackWithAutoParam);
	}
	if (should_notify) {
		notifyParamModifiedInSomeWay(modelStackWithAutoParam, oldValue, false, true, true);
	}

	FOR_EACH_PARAM_END
}

void PatchCableSet::generateRepeats(ModelStackWithParamCollection* modelStack, uint32_t oldLength, uint32_t newLength,
                                    bool shouldPingpong) {

	FOR_EACH_FLAGGED_PARAM(modelStack->summary->whichParamsAreAutomated)

	patchCables[c].param.generateRepeats(oldLength, newLength, shouldPingpong);

	FOR_EACH_PARAM_END

	forEachDormantCurve(*this, modelStack->summary->whichParamsAreAutomated,
	                    [&](int32_t c) { patchCables[c].param.generateRepeats(oldLength, newLength, shouldPingpong); });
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
		patchCables[i].param.appendParam(&otherPatchCableSet->patchCables[c].param, oldLength,
		                                 reverseThisRepeatWithLength, pingpongingGenerally);
	}

	FOR_EACH_PARAM_END

	forEachDormantCurve(*otherPatchCableSet, otherModelStack->summary->whichParamsAreAutomated, [&](int32_t c) {
		const PatchCable& other = otherPatchCableSet->patchCables[c];
		int32_t i = getPatchCableIndex(other.from, other.destinationParamDescriptor);
		if (i != 255) {
			patchCables[i].param.appendParam(&otherPatchCableSet->patchCables[c].param, oldLength,
			                                 reverseThisRepeatWithLength, pingpongingGenerally);
		}
	});

	ticksTilNextEvent = 0;
}

void PatchCableSet::trimToLength(uint32_t newLength, ModelStackWithParamCollection* modelStack, Action* action,
                                 bool maySetupPatching) {

	bool anyStoppedBeingAutomated = false;

	FOR_EACH_FLAGGED_PARAM(modelStack->summary->whichParamsAreAutomated)

	int32_t paramId = getParamId(patchCables[c].destinationParamDescriptor, patchCables[c].from);
	AutoParam* param = &patchCables[c].param;

	ModelStackWithAutoParam* modelStackWithAutoParam = modelStack->addAutoParam(paramId, param);
	param->trimToLength(newLength, action, modelStackWithAutoParam);

	if (!param->hasInterpolationIncrement(shouldInterpolateWithFloat(modelStackWithAutoParam))) {
		unflagCable(modelStack->summary->whichParamsAreInterpolating, c);

		bool stillAutomated = param->isAutomated();
		if (!stillAutomated) {
			anyStoppedBeingAutomated = true;
			unflagCable(modelStack->summary->whichParamsAreAutomated, c);
		}
	}

	FOR_EACH_PARAM_END

	forEachDormantCurve(*this, modelStack->summary->whichParamsAreAutomated, [&](int32_t c) {
		int32_t param_id = getParamId(patchCables[c].destinationParamDescriptor, patchCables[c].from);
		patchCables[c].param.trimToLength(newLength, action, modelStack->addAutoParam(param_id, &patchCables[c].param));
	});

	if (maySetupPatching && anyStoppedBeingAutomated) {
		// In case the absence of automation here, presumably in conjunction with a value of 0, means this Cable is now
		// inconsequential and can be deleted.
		setupPatching(modelStack);
	}

	ticksTilNextEvent = 0;
}

PLACE_SDRAM_TEXT void PatchCableSet::shiftHorizontally(ModelStackWithParamCollection* modelStack, int32_t amount,
                                                       int32_t effectiveLength) {
	FOR_EACH_FLAGGED_PARAM(modelStack->summary->whichParamsAreAutomated)
	patchCables[c].param.shiftHorizontally(amount, effectiveLength);
	FOR_EACH_PARAM_END
	forEachDormantCurve(*this, modelStack->summary->whichParamsAreAutomated,
	                    [&](int32_t c) { patchCables[c].param.shiftHorizontally(amount, effectiveLength); });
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
	int32_t param_id = modelStack->paramId;
	dissectParamId(param_id, &paramDescriptor, &s);
	AutoParam* autoParam = getParam(modelStack, s, paramDescriptor, allowCreation);
	// Creating a cable sets up patching, which writes other cables' IDs onto the stack.
	return modelStack->addParamId(param_id)->addAutoParam(autoParam);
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
		    param->processCurrentPos(modelStackWithAutoParam, reversed, didPingpong);
		ticksTilNextEvent = std::min(ticksTilNextEvent, ticks_til_next_event_this_cable);

		if (param->hasInterpolationIncrement(shouldInterpolateWithFloat(modelStackWithAutoParam))) {
			flagCable(modelStack->summary->whichParamsAreInterpolating, c);
		}
		FOR_EACH_PARAM_END
	}
}

// An overdub's clone calls this at a loop point (ParamManager::cloneParamCollectionsFrom()), so it stays in
// internal RAM.
void PatchCableSet::beenCloned(bool copyAutomation, int32_t reverseDirectionWithLength) {
	resolvedVersion_ = 0;
	// The source's ramps stay with it.
	forgetRampSteps();
	int32_t c;
	// Every cable, including one patching can't use now, e.g. a route controlling the depth of a route a linked clear
	// removed, which becomes usable again once the route returns.
	for (c = 0; std::cmp_less(c, numPatchCables); c++) {
		patchCables[c].param.rebindClipValueAfterMove(&patchCables[c].clipValue);
		patchCables[c].param.beenCloned(copyAutomation, reverseDirectionWithLength);
	}

	// This initialization avoids a rare crash! (Ok that comment was from ages ago; not sure about now.)
	for (; c < kMaxNumPatchCables; c++) {
		patchCables[c].param.rebindClipValueAfterMove(&patchCables[c].clipValue);
		patchCables[c].param.init();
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
	if (destinations[GLOBALITY_LOCAL] == nullptr) {
		// No local destinations: drop the local bits, everything below FIRST_GLOBAL
		for (int32_t i = 0; i < kMaxNumUnsignedIntegerstoRepAllParams; i++) {
			const int32_t below = params::FIRST_GLOBAL - i * 32; // This word's bits under FIRST_GLOBAL
			if (below >= 32) {
				patchedParams_[i] = 0;
			}
			else if (below > 0) {
				patchedParams_[i] &= ~((uint32_t{1} << below) - 1);
			}
		}
	}
	if (destinations[GLOBALITY_GLOBAL] == nullptr) {
		// No global destinations: drop the global bits, FIRST_GLOBAL and up
		for (int32_t i = 0; i < kMaxNumUnsignedIntegerstoRepAllParams; i++) {
			const int32_t below = params::FIRST_GLOBAL - i * 32;
			if (below <= 0) {
				patchedParams_[i] = 0;
			}
			else if (below < 32) {
				patchedParams_[i] &= (uint32_t{1} << below) - 1;
			}
		}
	}

	// After the destination tables, which the clone can't patch without.
	for (c = 0; std::cmp_less(c, numPatchCables); c++) {
		if (patchCables[c].param.isAutomated()) {
			prepareRampSteps(kMaxNumPatchCables);
			break;
		}
	}
}

void PatchCableSet::readPatchCablesFromFile(Deserializer& reader, int32_t readAutomationUpToPos) {
	numPatchCables = 0;
	bool skippedCables = false;

	// These are for loading in old-format presets, back when only one "range adjustable cable" was allowed.
	PatchSource rangeAdjustableCableS = PatchSource::NOT_AVAILABLE;
	int32_t rangeAdjustableCableP = 255;

	char const* tagName;
	reader.match('[');
	while (reader.match('{') && *(tagName = reader.readNextTagOrAttributeName())) { // box and name.
		if (!strcmp(tagName, "patchCable")) {
			reader.match('{'); // inner object value.
			int32_t numCablesAtStartOfThing = numPatchCables;
			bool skippedDepthCable = false;
			// Without a slot, the cable is dropped: its amount and automation aren't read, so their value is skipped
			// as an unknown field's is.
			bool no_slot = numPatchCables >= kMaxNumPatchCables;

			PatchSource source = PatchSource::NONE;
			ParamDescriptor destinationParamDescriptor;
			destinationParamDescriptor.setToNull();
			ClipParamValue temp_clip;
			AutoParam tempParam;
			tempParam.bindClipValue(&temp_clip);
			bool has_layered_value = false;
			Polarity polarity = Polarity::BIPOLAR;
			bool rangeAdjustable = false;
			// A song marks a route a clip lacks while routes controlling its depth remain: those load, it doesn't.
			bool absent = false;
			while (*(tagName = reader.readNextTagOrAttributeName())) {
				if (!strcmp(tagName, "source")) {
					source = stringToSource(reader.readTagOrAttributeValue());
					if (source == PatchSource::AFTERTOUCH) {
						// Before polarity was saved (1.3), aftertouch always behaved like a (legacy) unipolar cable
						polarity = Polarity::UNIPOLAR_LEGACY;
					}
				}
				else if (!strcmp(tagName, "destination")) {
					const params::ParamType p = params::fileStringToParam(params::Kind::UNPATCHED_SOUND,
					                                                      reader.readTagOrAttributeValue(), true);
					// A destination of "none", or one this firmware doesn't know, leaves the cable without one, so
					// it's dropped: there's no param for it to patch to
					if (p != params::GLOBAL_NONE) {
						destinationParamDescriptor.setToHaveParamOnly(p);
					}
				}
				else if (!strcmp(tagName, "amount")) {
					if (!no_slot) {
						tempParam.readFromFile(reader, readAutomationUpToPos);
					}
				}
				else if (strcmp(tagName, "amountLayered") == 0 && !no_slot) {
					Error error = tempParam.readLayeredFromFile(reader, readAutomationUpToPos);
					has_layered_value = error != Error::FILE_UNSUPPORTED;
					// Without memory for all its nodes, the song fails to load, rather than losing the curve.
					if (error == Error::INSUFFICIENT_RAM) {
						reader.reportError(error);
					}
				}
				else if (!strcmp(tagName, "rangeAdjustable")) { // Files before V3.2 had this
					rangeAdjustable = reader.readTagOrAttributeValueInt();
				}
				else if (!strcmp(tagName, "polarity")) {
					polarity = stringToPolarity(reader.readTagOrAttributeValue());
				}
				else if (strcmp(tagName, "absent") == 0) {
					absent = reader.readTagOrAttributeValueInt() != 0;
				}
				else if (!strcmp(tagName, "depthControlledBy")) {
					reader.match('[');
					while (reader.match('{') && *(tagName = reader.readNextTagOrAttributeName())) {
						if (!strcmp(tagName, "patchCable")) {
							reader.match('{');
							PatchSource rangeSource = PatchSource::NONE;
							ClipParamValue temp_range_clip;
							AutoParam tempRangeParam;
							tempRangeParam.bindClipValue(&temp_range_clip);
							bool has_layered_range = false;
							Polarity rangePolarity = Polarity::BIPOLAR;
							// A slot for this cable, and for the one whose depth it controls if the clip has that
							// route, or it's dropped unread.
							bool no_range_slot = numPatchCables >= kMaxNumPatchCables - (absent ? 0 : 1);
							while (*(tagName = reader.readNextTagOrAttributeName())) {
								if (!strcmp(tagName, "source")) {
									rangeSource = stringToSource(reader.readTagOrAttributeValue());
								}
								else if (!strcmp(tagName, "amount")) {
									if (!no_range_slot) {
										tempRangeParam.readFromFile(reader, readAutomationUpToPos);
									}
								}
								else if (strcmp(tagName, "amountLayered") == 0 && !no_range_slot) {
									Error error = tempRangeParam.readLayeredFromFile(reader, readAutomationUpToPos);
									has_layered_range = error != Error::FILE_UNSUPPORTED;
									if (error == Error::INSUFFICIENT_RAM) {
										reader.reportError(error);
									}
								}
								else if (!strcmp(tagName, "polarity")) {
									rangePolarity = stringToPolarity(reader.readTagOrAttributeValue());
								}
								reader.exitTag();
							}
							reader.match('}'); // leave value
							reader.match('}'); // leave box.
							if (no_range_slot) {
								skippedDepthCable |= rangeSource != PatchSource::NONE;
							}
							else if (rangeSource != PatchSource::NONE
							         && (has_layered_range || tempRangeParam.containsSomething(0))) {
								// Ensure no previous patch cable matches this combination
								for (int32_t c = numCablesAtStartOfThing; c < numPatchCables; c++) {
									if (patchCables[c].from == rangeSource) {
										goto doneWithThisRangeCable;
									}
								}

								// And write this range-adjusting cable's details
								patchCables[numPatchCables].from = rangeSource;
								patchCables[numPatchCables].param.cloneFrom(&tempRangeParam, true);
								// Copying the curve needs memory too.
								if (patchCables[numPatchCables].param.nodeCount() != tempRangeParam.nodeCount()) {
									reader.reportError(Error::INSUFFICIENT_RAM);
								}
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
			if (no_slot) {
				skippedCables |= source != PatchSource::NONE && !destinationParamDescriptor.isNull();
			}
			else if (absent && source != PatchSource::NONE && !destinationParamDescriptor.isNull()) {
				skippedCables |= skippedDepthCable;
				for (int32_t c = numCablesAtStartOfThing; c < numPatchCables; c++) {
					patchCables[c].destinationParamDescriptor = destinationParamDescriptor;
					patchCables[c].destinationParamDescriptor.addSource(source);
				}
			}
			else if (source != PatchSource::NONE && !destinationParamDescriptor.isNull()
			         && (has_layered_value || tempParam.containsSomething(0))) {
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

				// Its depth cables were read only while they left it a slot.
				skippedCables |= skippedDepthCable;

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
				patchCables[numPatchCables].param.cloneFrom(&tempParam, true);
				// Copying the curve needs memory too.
				if (patchCables[numPatchCables].param.nodeCount() != tempParam.nodeCount()) {
					reader.reportError(Error::INSUFFICIENT_RAM);
				}
				patchCables[numPatchCables].polarity = polarity;
				numPatchCables++;
			}
			else {
abandonThisCable:
				// Discard any range-adjusting ones we'd just done above
				for (int32_t c = numCablesAtStartOfThing; c < numPatchCables; c++) {
					patchCables[c].param.deleteAutomationBasicForSetup();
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

	if (skippedCables) {
		display->displayError(Error::TOO_MANY_PATCH_CABLES);
	}
}

void PatchCableSet::writePatchCablesToFile(Serializer& writer, bool writeAutomation) {
	if (!numPatchCables) {
		return;
	}

	// Writing can run MIDI input, which may create, delete or reorder cables. Take every route, with the amount a
	// preset save records for it, before writing anything, and find a cable by its route only to write its curve.
	struct Route {
		ParamDescriptor destination;
		PatchSource from;
		Polarity polarity;
		int32_t amount;
	};
	std::array<Route, kMaxNumPatchCables> routes{};
	int32_t num_routes = numPatchCables;
	for (int32_t c = 0; c < num_routes; c++) {
		const PatchCable& cable = patchCables[c];
		// A preset saves the clip's strength under any automation, as for any parameter. A layered value can exceed
		// the strength rendering plays, e.g. after a shared baseline change, so it holds the strength heard.
		routes[c] = {.destination = cable.destinationParamDescriptor,
		             .from = cable.from,
		             .polarity = cable.polarity,
		             .amount =
		                 std::clamp(cable.param.getClipValue(), -PatchCable::kMaxStrength, PatchCable::kMaxStrength)};
	}

	// A song holds the cable's whole state in one string. Write it from a copy made before writing any of the route:
	// writing can run MIDI input, which may move, replace or delete the cable, and playback, which moves its value.
	// The polarity written comes from the same cable, so the song never pairs one cable's polarity with another's
	// strength.
	enum class Taken : uint8_t { COPY, AMOUNT, GONE };
	auto take = [&](const Route& route, AutoParamSnapshot& copy, Polarity& polarity) {
		polarity = route.polarity;
		if (!writeAutomation) {
			return Taken::AMOUNT;
		}
		uint8_t c = getPatchCableIndex(route.from, route.destination);
		if (c == 255) {
			return Taken::GONE;
		}
		if (!copy.take(patchCables[c].param, &patchCables[c].clipValue)) {
			// Without memory for the copy, write the amount alone, and fail the save.
			writer.reportError(Error::INSUFFICIENT_RAM);
			return Taken::AMOUNT;
		}
		polarity = patchCables[c].polarity;
		return Taken::COPY;
	};

	// A route whose primary route has no strength loads as nothing, so a preset save records it at zero.
	auto write_amount = [&](const Route& route, AutoParamSnapshot* copy, bool loads_as_nothing = false) {
		writer.insertCommaIfNeeded();
		writer.write("\n");
		writer.printIndents();
		if (copy != nullptr) {
			writer.writeTagNameAndSeperator("amountLayered");
			writer.write("\"");
			copy->param().writeLayeredToFile(writer);
			writer.write("\"");
			return;
		}
		writer.writeTagNameAndSeperator("amount");
		writer.write("\"");
		std::array<char, 11> amount{'0', 'x'};
		intToHex(route.amount, &amount[2]);
		writer.write(amount.data());
		writer.write("\"");
		if (!writeAutomation) {
			PresetSaveValues::record(this, getParamId(route.destination, route.from),
			                         loads_as_nothing ? 0 : route.amount, route.polarity);
		}
	};

	// Writes a route to a parameter, with the routes controlling its depth. A placeholder stands in for a route a
	// clip lost, e.g. turned down to zero, while routes controlling its depth remain: a song keeps them under a primary
	// route marked absent, which reads back as none, taking no cable, so recreating the route restores their
	// automation.
	auto write_primary = [&](const Route& route, bool placeholder) {
		AutoParamSnapshot copy;
		Polarity polarity = route.polarity;
		Taken taken = placeholder ? Taken::GONE : take(route, copy, polarity);
		bool copied = taken == Taken::COPY;
		// A route gone since the routes were taken, e.g. cleared by MIDI input the write ran, is written as a
		// placeholder too, so the routes controlling its depth keep their curves.
		placeholder = taken == Taken::GONE;
		writer.writeOpeningTagBeginning("patchCable", true);
		writer.writeAttribute("source", sourceToString(route.from));
		writer.writeAttribute("destination", params::paramNameForFile(params::Kind::UNPATCHED_SOUND,
		                                                              route.destination.getJustTheParam()));
		writer.writeAttribute("polarity", polarityToFileString(polarity).data());
		if (placeholder) {
			writer.writeAttribute("absent", 1);
		}
		else {
			write_amount(route, copied ? &copy : nullptr);
		}

		// See if another cable(s) controls the range/depth of this cable
		ParamDescriptor paramDescriptor = route.destination;
		paramDescriptor.addSource(route.from);
		bool anyDepthControllingCablesFound = false;
		for (int32_t d = 0; d < num_routes; d++) {
			const Route& depth = routes[d];
			if (depth.destination == paramDescriptor) {
				AutoParamSnapshot depth_copy;
				Polarity depth_polarity = depth.polarity;
				Taken taken = take(depth, depth_copy, depth_polarity);
				// A song doesn't keep a route gone since the routes were taken, e.g. deleted by MIDI input the write
				// ran: written from what was taken, it would load without its curve.
				if (taken == Taken::GONE) {
					continue;
				}
				bool depth_copied = taken == Taken::COPY;
				if (!anyDepthControllingCablesFound) {
					anyDepthControllingCablesFound = true;
					writer.writeOpeningTagEnd();
					writer.writeArrayStart("depthControlledBy");
				}

				writer.writeOpeningTagBeginning("patchCable", true);
				writer.writeAttribute("source", sourceToString(depth.from));
				writer.writeAttribute("polarity", polarityToFileString(depth_polarity).data());
				write_amount(depth, depth_copied ? &depth_copy : nullptr, route.amount == 0);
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
	};
	auto has_primary = [&](ParamDescriptor depth_destination) {
		for (int32_t c = 0; c < num_routes; c++) {
			if (routes[c].destination.isJustAParam()
			    && getParamId(routes[c].destination, routes[c].from) == static_cast<int32_t>(depth_destination.data)) {
				return true;
			}
		}
		return false;
	};

	// Patch cables
	writer.writeArrayStart("patchCables");
	for (int32_t c = 0; c < num_routes;
	     c++) { // I have a feeling this should actually only do up to "numUsablePatchCables"... otherwise we end up
		        // with like FM-related cables written to file for a subtractive preset... etc.
		if (routes[c].destination.isJustAParam()) {
			write_primary(routes[c], false);
		}
	}
	// A preset loads a depth route without its primary route as nothing, so only a song keeps one.
	for (int32_t d = 0; writeAutomation && d < num_routes; d++) {
		ParamDescriptor depth_destination = routes[d].destination;
		if (depth_destination.isJustAParam() || has_primary(depth_destination)) {
			continue;
		}
		bool written = false;
		for (int32_t earlier = 0; earlier < d; earlier++) {
			written = written || routes[earlier].destination == depth_destination;
		}
		if (!written) {
			PatchSource from = depth_destination.getBottomLevelSource();
			write_primary({.destination = depth_destination.getDestination(),
			               .from = from,
			               .polarity = PatchCable::getDefaultPolarity(from),
			               .amount = 0},
			              true);
		}
	}
	writer.writeArrayEnding("patchCables");
}

int32_t PatchCableSet::getParamId(ParamDescriptor destinationParamDescriptor, PatchSource s) {
	destinationParamDescriptor.addSource(s);
	return destinationParamDescriptor.data;
}

bool PatchCableSet::isValidParamId(uint32_t paramId) {
	// A route is a parameter with one source, or, for a range-adjusting route, the source of another route to it.
	uint32_t p = paramId & 0xFF;
	uint32_t source = (paramId >> 8) & 0xFF;
	uint32_t range_source = (paramId >> 16) & 0xFF;
	if (p >= params::kNumParams || source >= kNumPatchSources
	    || (range_source != 0xFF && range_source >= kNumPatchSources)) {
		return false;
	}
	// Rebuild the descriptor, so no reserved bit can make patching classify the route differently.
	ParamDescriptor canonical;
	if (range_source == 0xFF) {
		canonical.setToHaveParamAndSource(static_cast<int32_t>(p), static_cast<PatchSource>(source));
	}
	else {
		canonical.setToHaveParamAndTwoSources(static_cast<int32_t>(p), static_cast<PatchSource>(source),
		                                      static_cast<PatchSource>(range_source));
	}
	return canonical.data == paramId;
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
			prepareRampSteps(kMaxNumPatchCables);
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
	int32_t param_id = modelStack->paramId;
	dissectParamId(param_id, &destinationParamDescriptor, &s);

	int32_t c = getPatchCableIndex(s, destinationParamDescriptor, modelStack, true);
	// Creating a cable sets up patching, which writes other cables' IDs onto the stack: an undo record's own.
	modelStack->addParamId(param_id);
	if (c == 255) {
		return;
	}
	AutoParam* param = &patchCables[c].param;

	ModelStackWithAutoParam* modelStackWithParam = modelStack->addAutoParam(param);

	param->swapState(state, modelStackWithParam);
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
			param->deleteAutomation(action, modelStack->addAutoParam(ids[i], param));
		}
	}
	modelStack->summary->resetAutomationRecord(kNumUnsignedIntegersToRepPatchCables - 1);
	modelStack->summary->resetInterpolationRecord(kNumUnsignedIntegersToRepPatchCables - 1);
}

PLACE_SDRAM_TEXT void PatchCableSet::nudgeNonInterpolatingNodesAtPos(int32_t pos, int32_t offset,
                                                                     int32_t lengthBeforeLoop, Action* action,
                                                                     ModelStackWithParamCollection* modelStack) {

	bool anyStoppedBeingAutomated = false;

	FOR_EACH_FLAGGED_PARAM(modelStack->summary->whichParamsAreAutomated)

	int32_t paramId = getParamId(patchCables[c].destinationParamDescriptor, patchCables[c].from);
	AutoParam* param = &patchCables[c].param;
	ModelStackWithAutoParam* modelStackWithParam = modelStack->addAutoParam(paramId, param);

	param->nudgeNonInterpolatingNodesAtPos(pos, offset, lengthBeforeLoop, action, modelStackWithParam);

	if (!param->hasInterpolationIncrement(shouldInterpolateWithFloat(modelStackWithParam))) {
		unflagCable(modelStack->summary->whichParamsAreInterpolating, c);

		bool stillAutomated = param->isAutomated();
		if (!stillAutomated) {
			anyStoppedBeingAutomated = true;
			unflagCable(modelStack->summary->whichParamsAreAutomated, c);
		}
	}

	FOR_EACH_PARAM_END

	forEachDormantCurve(*this, modelStack->summary->whichParamsAreAutomated, [&](int32_t c) {
		int32_t param_id = getParamId(patchCables[c].destinationParamDescriptor, patchCables[c].from);
		patchCables[c].param.nudgeNonInterpolatingNodesAtPos(pos, offset, lengthBeforeLoop, action,
		                                                     modelStack->addAutoParam(param_id, &patchCables[c].param));
	});

	if (anyStoppedBeingAutomated) {
		// In case the absence of automation here, presumably in conjunction with a value of 0, means this Cable is now
		// inconsequential and can be deleted.
		setupPatching(modelStack);
	}
}

int32_t PatchCableSet::paramValueToKnobPos(int32_t paramValue, ModelStackWithAutoParam* modelStack) {
	// A layered value can exceed the strength rendering plays, e.g. after a clip value change. Show what plays.
	paramValue = std::clamp(paramValue, -PatchCable::kMaxStrength, PatchCable::kMaxStrength);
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
	patchCables[c].param.notifyPingpongOccurred(shouldInterpolateWithFloat(modelStack->addParamId(paramId)));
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

	patchCable->param.setCurrentValueBasicForSetup(cable.defaultVelocityToLevel);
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
	// A route this clip doesn't have plays nothing, unless the control edits the shared baseline.
	int32_t baseline = (layer == ControlLayer::PRESET && presetValues_ != nullptr) ? *presetValues_->find(paramId) : 0;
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
