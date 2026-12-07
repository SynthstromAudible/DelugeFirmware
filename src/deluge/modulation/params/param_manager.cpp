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

#include "modulation/params/param_manager.h"
#include "definitions_cxx.hpp"
#include "gui/views/view.h"
#include "memory/general_memory_allocator.h"
#include "memory/heaps.h"
#include "model/clip/instrument_clip.h"
#include "model/model_stack.h"
#include "model/project_bridge/lane_target.h"
#include "model/song/song.h"
#include "modulation/midi/midi_param_collection.h"
#include "modulation/params/arp_param_set.h"
#include "modulation/params/lane_publication.h"
#include "modulation/params/param_collection.h"
#include "modulation/params/param_set.h"
#include "modulation/params/tick_interpolation.h"
#include "modulation/patch/patch_cable_set.h"
#include "playback/playback_handler.h"
#include "processing/players/binding.h"
#include <algorithm>
#include <new>
#include <span>

ParamManager::ParamManager() {
	for (auto& summary : summaries) {
		summary = {0};
	}
	expressionParamSetOffset = 0;
	arpParamSetOffset = kNoArpSlot;
}

namespace {
/// @brief Allocate an arp set for @p arp, or report that none is wanted.
/// @return The memory (nullptr when @p arp is empty), or nullopt when memory ran out.
std::optional<void*> arpMemoryFor(std::optional<deluge::arp::Owner> arp) {
	if (!arp) {
		return nullptr;
	}
	void* memory = deluge::memory::alloc_external(sizeof(ArpParamSet), alignof(ArpParamSet));
	if (memory == nullptr) {
		return std::nullopt;
	}
	return memory;
}

/// @brief Construct the arp set of @p owner in @p memory and give it its starting values.
ArpParamSet* placeArpParamSet(void* memory, ParamCollectionSummary* summary, deluge::arp::Owner owner) {
	auto* set = new (memory) ArpParamSet(summary, owner);
	set->set_to_defaults();
	return set;
}
} // namespace

ParamManager::~ParamManager() {
	destructAndForgetParamCollections();
}

ParamManagerForTimeline* ParamManager::toForTimeline() {
	FREEZE_WITH_ERROR("E407");
	return nullptr;
}

ParamManagerForTimeline* ParamManagerForTimeline::toForTimeline() {
	return this;
}

Error ParamManager::setupMIDI() {
	void* memoryArp = deluge::memory::alloc_external(sizeof(ArpParamSet), alignof(ArpParamSet));
	if (memoryArp == nullptr) {
		return Error::INSUFFICIENT_RAM;
	}
	void* memory = deluge::memory::alloc_fast(sizeof(MIDIParamCollection));
	if (!memory) {
		delugeDealloc(memoryArp);
		return Error::INSUFFICIENT_RAM;
	}

	destructAndForgetMainParamCollections(); // Don't leak a previous setup. Leaves any expression params in slot 0
	summaries[2] = summaries[0];             // Shuffle the expression params over.
	summaries[0].paramCollection = new (memory) MIDIParamCollection(&summaries[0]);
	summaries[1] = {0};
	summaries[1].paramCollection = placeArpParamSet(memoryArp, &summaries[1], deluge::arp::Owner::CLIP);
	summaries[3] = {0};
	expressionParamSetOffset = 2;
	arpParamSetOffset = 1;
	return Error::NONE;
}

Error ParamManager::setupUnpatched(std::optional<deluge::arp::Owner> arp) {
	const std::optional<void*> memoryArp = arpMemoryFor(arp);
	if (!memoryArp) {
		return Error::INSUFFICIENT_RAM;
	}
	void* memoryUnpatched = deluge::memory::alloc_fast(sizeof(UnpatchedParamSet));
	if (!memoryUnpatched) {
		delugeDealloc(*memoryArp);
		return Error::INSUFFICIENT_RAM;
	}

	destructAndForgetMainParamCollections(); // Don't leak a previous setup. Leaves any expression params in slot 0
	const uint8_t mains = arp ? 2 : 1;
	summaries[mains] = summaries[0]; // Shuffle the expression params over, rather than overwriting them
	summaries[0].paramCollection = new (memoryUnpatched) UnpatchedParamSet(&summaries[0]);
	if (arp) {
		summaries[1] = {0};
		summaries[1].paramCollection = placeArpParamSet(*memoryArp, &summaries[1], *arp);
	}
	summaries[mains + 1] = {0};
	expressionParamSetOffset = mains;
	arpParamSetOffset = arp ? 1 : kNoArpSlot;
	return Error::NONE;
}

Error ParamManager::setupArpOnly(deluge::arp::Owner arp) {
	void* memoryArp = deluge::memory::alloc_external(sizeof(ArpParamSet), alignof(ArpParamSet));
	if (memoryArp == nullptr) {
		return Error::INSUFFICIENT_RAM;
	}
	destructAndForgetMainParamCollections(); // Don't leak a previous setup. Leaves any expression params in slot 0
	summaries[1] = summaries[0];             // Shuffle the expression params over
	summaries[0] = {0};
	summaries[0].paramCollection = placeArpParamSet(memoryArp, &summaries[0], arp);
	summaries[2] = {0};
	expressionParamSetOffset = 1;
	arpParamSetOffset = 0;
	return Error::NONE;
}

Error ParamManager::setupWithPatching() {
	void* memoryUnpatched = deluge::memory::alloc_fast(sizeof(UnpatchedParamSet));
	if (!memoryUnpatched) {
		return Error::INSUFFICIENT_RAM;
	}

	void* memoryPatched = deluge::memory::alloc_fast(sizeof(PatchedParamSet));
	if (!memoryPatched) {
ramError2:
		delugeDealloc(memoryUnpatched);
		return Error::INSUFFICIENT_RAM;
	}

	void* memoryPatchCables = deluge::memory::alloc_fast(sizeof(PatchCableSet));
	if (!memoryPatchCables) {
		delugeDealloc(memoryPatched);
		goto ramError2;
	}

	void* memoryArp = deluge::memory::alloc_external(sizeof(ArpParamSet), alignof(ArpParamSet));
	if (memoryArp == nullptr) {
		delugeDealloc(memoryPatchCables);
		delugeDealloc(memoryPatched);
		goto ramError2;
	}

	destructAndForgetMainParamCollections(); // Don't leak a previous setup. Leaves any expression params in slot 0
	summaries[4] = summaries[0];             // Shuffle the expression params over, rather than overwriting them
	summaries[0].paramCollection = new (memoryUnpatched) UnpatchedParamSet(&summaries[0]);
	summaries[1].paramCollection = new (memoryPatched) PatchedParamSet(&summaries[1]);
	summaries[2].paramCollection = new (memoryPatchCables) PatchCableSet(&summaries[2]);
	summaries[3] = {0};
	summaries[3].paramCollection = placeArpParamSet(memoryArp, &summaries[3], deluge::arp::Owner::SOUND);
	summaries[5] = {0};
	expressionParamSetOffset = 4;
	arpParamSetOffset = 3;
	return Error::NONE;
}

// Make sure other isn't NULL before you call this, you muppet.
void ParamManager::receive(ParamManager& made) {
	takeFrom(&made, true);
}

void ParamManager::receiveMains(ParamManager& made) {
	takeFrom(&made, false);
}

void ParamManager::takeFrom(ParamManager* other, bool stealExpressionParams) {
	if (!other) {
		FREEZE_WITH_ERROR("E413");
	}
	// don't steal from ourselves
	if (other == this) {
		return;
	}

	int32_t mpeParamsOffsetOther = other->getExpressionParamSetOffset();
	int32_t mpeParamsOffsetHere = getExpressionParamSetOffset();
	int32_t stopAtOther = mpeParamsOffsetOther;

	// Main collections already owned by the destination are about to be
	// overwritten. Release them while retaining its expression collection.
	for (int32_t i = 0; i < mpeParamsOffsetHere; i++) {
		if (summaries[i].paramCollection) {
			summaries[i].paramCollection->~ParamCollection();
			delugeDealloc(summaries[i].paramCollection);
			summaries[i] = {0};
		}
	}

	// If we're planning to steal expression params, and yes "other" does in fact have them...
	if (stealExpressionParams && other->summaries[stopAtOther].paramCollection) {

		// If "here" has them too, we'll just keep these, and destruct "other"'s ones
		if (summaries[mpeParamsOffsetHere].paramCollection) {
			other->summaries[stopAtOther].paramCollection->~ParamCollection();
			delugeDealloc(other->summaries[stopAtOther].paramCollection);
			other->summaries[stopAtOther] = {0};
		}

		// Otherwise, yup, proceed to steal them
		else {
			stopAtOther++;
		}
	}

	ParamCollectionSummary hereMpeParamsOrNull = summaries[mpeParamsOffsetHere];

	int32_t i;
	for (i = 0; i < stopAtOther; i++) {
		summaries[i] = other->summaries[i];
		other->summaries[i] = {0};
	}

	summaries[stopAtOther] = hereMpeParamsOrNull; // Could the expression params, or NULL
	if (hereMpeParamsOrNull.paramCollection) {
		summaries[stopAtOther + 1] = {0}; // If that was expression params, write the actual terminating NULL here
	}
	// - but not otherwise, cos we could have overflowed past the array's size!
	expressionParamSetOffset = mpeParamsOffsetOther;
	arpParamSetOffset = other->arpParamSetOffset;

	other->summaries[0] = other->summaries[stopAtOther];
	for (int32_t j = 1; j < PARAM_COLLECTIONS_STORAGE_NUM; j++) {
		other->summaries[j] = {0};
	}
	other->expressionParamSetOffset = 0;
	other->arpParamSetOffset = kNoArpSlot;
}

ArpParamSet* ParamManager::getArpParamSet() {
	ParamCollectionSummary* summary = getArpParamSetSummary();
	return summary != nullptr ? static_cast<ArpParamSet*>(summary->paramCollection) : nullptr;
}

void ParamManager::bindMainParamSetDomStores() {
	if (!containsAnyMainParamCollections()) {
		return; // MIDI / expression-only: no main ParamSet to bind
	}
	// summaries[0] is the unpatched set for every main-collection manager (a host chain's and a Sound's).
	static_cast<ParamSet*>(summaries[0].paramCollection)->bindDomStore();
	// summaries[1] is the patched set of a full-synth manager (setupWithPatching); a kit's clip-level manager holds
	// its arp's set there, which binds below too (binding is idempotent).
	if (summaries[1].paramCollection != nullptr) {
		static_cast<ParamSet*>(summaries[1].paramCollection)->bindDomStore();
	}
	// Expression (MPE) set, if present — also a ParamSet (at expressionParamSetOffset, not a fixed slot).
	if (ExpressionParamSet* expression = getExpressionParamSet()) {
		expression->bindDomStore();
	}
	if (ArpParamSet* arp = getArpParamSet()) {
		arp->bindDomStore();
	}
}

Error ParamManager::cloneParamCollectionsFrom(ParamManager const* other, bool copyAutomation,
                                              bool cloneExpressionParams, int32_t reverseDirectionWithLength) {

	ParamCollectionSummary mpeParamsOrNullHere = *getExpressionParamSetSummary();
	// Paul: Prevent MPE data from not getting exchanged with a newly allocated pointer if we allocate the same params
	// for another clip
	if (this != other) {
		if (mpeParamsOrNullHere.paramCollection) {
			cloneExpressionParams = false; // If we already have expression params, then just don't clone from "other".
		}
	}

	// First, allocate the memories
	ParamCollectionSummary
	    newSummaries[PARAM_COLLECTIONS_STORAGE_NUM]; // Temporary separate storage, so we can clone from self (when this
	                                                 // function is called from beenCloned()).

	ParamCollectionSummary* __restrict__ newSummary = newSummaries;
	ParamCollectionSummary const* otherSummary =
	    other->summaries; // Not __restrict__, because other might be the same as this!
	ParamCollectionSummary const* otherStopAt = &other->summaries[other->expressionParamSetOffset];

	if (cloneExpressionParams && otherStopAt->paramCollection) {
		otherStopAt++;
	}

	// Clone each collection into freshly-allocated memory via its virtual clone() (real copy construction
	// where the subclass overrides it; otherwise the base clone() byte-copies). On
	// failure, destruct + free the collections already cloned this pass.
	while (otherSummary != otherStopAt) {
		Error error = otherSummary->paramCollection->clone(newSummary->paramCollection, copyAutomation,
		                                                   reverseDirectionWithLength);
		if (error != Error::NONE) {
			while (newSummary != newSummaries) {
				newSummary--;
				newSummary->paramCollection->~ParamCollection();
				delugeDealloc(newSummary->paramCollection);
			}

			if (this == other) {
				// beenCloned() runs on a shallow copy of a NoteRow, so none of these pointers - expression included -
				// belong to us yet. Keeping any of them would free the original's collections when we're destructed.
				for (auto& summary : summaries) {
					summary = {0};
				}
				expressionParamSetOffset = 0;
				arpParamSetOffset = kNoArpSlot;
			}
			// Otherwise leave our existing collections untouched, rather than forgetting (and leaking) them
			return Error::INSUFFICIENT_RAM;
		}

		newSummary->cloneFlagsFrom(otherSummary);

		newSummary++;
		otherSummary++;
	}

	// Paul: If we move allocation position of the same clip mpe data was allocated above and doesn't require special
	// treatment
	if (this == other) {
		*newSummary = {0}; // Mark end of list
	}
	else {
		*newSummary = mpeParamsOrNullHere;
		if (mpeParamsOrNullHere.paramCollection) { // Check first, otherwise we'll overflow the array, I think...
			newSummary++;
			*newSummary = {0}; // Mark end of list
		}
	}

	// Any main collections we already owned are about to be overwritten - free them (keeping our expression params,
	// which were captured above). When cloning from self, the pointers aren't ours to free.
	if (this != other) {
		destructAndForgetMainParamCollections();
	}

	// And finally, copy the pointers and flags from newSummaries to our permanent summaries array.
	newSummary = newSummaries;
	ParamCollectionSummary* destSummaries = summaries;
	while (true) {
		*destSummaries = *newSummary;
		if (!newSummary->paramCollection) {
			break;
		}
		destSummaries++;
		newSummary++;
	}
	// Clear anything left past the terminator from a previous, longer layout
	for (destSummaries++; destSummaries != &summaries[PARAM_COLLECTIONS_STORAGE_NUM]; destSummaries++) {
		*destSummaries = {0};
	}

	expressionParamSetOffset = other->expressionParamSetOffset;
	arpParamSetOffset = other->arpParamSetOffset;

	return Error::NONE;
}

// This is only called once - for NoteRows after cloning an InstrumentClip.
void ParamManager::flattenReverseAutomation(int32_t reverseDirectionWithLength) {
	for (ParamCollectionSummary* summary = summaries; summary->paramCollection; summary++) {
		summary->paramCollection->flattenReverseAutomation(reverseDirectionWithLength);
	}
}

// Does *not* forget MPE params
void ParamManager::forgetParamCollections() {
	// Copy the whole summary, not just the pointer - otherwise the expression set inherits the automated/interpolating
	// flags of whatever main collection was in slot 0, and FOR_EACH_FLAGGED_PARAM would index past its params
	summaries[0] = *getExpressionParamSetSummary();
	for (int32_t i = 1; i < PARAM_COLLECTIONS_STORAGE_NUM; i++) {
		summaries[i] = {0};
	}
	expressionParamSetOffset = 0;
	arpParamSetOffset = kNoArpSlot;
}

// This one deletes MPE params too
void ParamManager::destructAndForgetParamCollections() {
	ParamCollectionSummary* summary = summaries;
	while (summary->paramCollection) {
		summary->paramCollection->~ParamCollection();
		delugeDealloc(summary->paramCollection);
		summary++;
	}

	summaries[0] = {0};
	expressionParamSetOffset = 0;
	arpParamSetOffset = kNoArpSlot;
}

void ParamManager::destructAndForgetMainParamCollections() {
	for (int32_t i = 0; i < expressionParamSetOffset; i++) {
		if (summaries[i].paramCollection) {
			summaries[i].paramCollection->~ParamCollection();
			delugeDealloc(summaries[i].paramCollection);
		}
	}
	forgetParamCollections(); // Shuffles any expression params down to the start
}

// Returns whether there is one / one could be created.
bool ParamManager::ensureExpressionParamSetExists(bool forDrum) {
	int32_t offset = getExpressionParamSetOffset();
	if (!summaries[offset].paramCollection) {

		void* memory = deluge::memory::alloc_fast(sizeof(ExpressionParamSet));
		if (!memory) {
			return false;
		}

		summaries[offset].paramCollection = new (memory) ExpressionParamSet(&summaries[offset], forDrum);
		summaries[offset + 1] = {0};
		// A new set to play: its instrument's expression player takes it at the render's next block start
		ParamCollection::noteSetChanged();
	}
	return true;
}

ExpressionParamSet* ParamManager::getOrCreateExpressionParamSet(bool forDrum) {
	if (!ensureExpressionParamSetExists(forDrum)) {
		return nullptr;
	}

	return getExpressionParamSet();
}

ModelStackWithParamCollection* ParamManager::getPatchCableSet(ModelStackWithThreeMainThings const* modelStack) {
	if (!summaries[2].paramCollection) {
		FREEZE_WITH_ERROR("E412");
	}
	return modelStack->addParamCollection(summaries[2].paramCollection, &summaries[2]);
}

ParamManagerForTimeline::ParamManagerForTimeline() {
	ticksSkipped = 0;
	ticksTilNextEvent = 0;
}

// Even if it's just expression params.
void ParamManagerForTimeline::ensureSomeParamCollections() {
	if (!summaries[0].paramCollection) {
		FREEZE_WITH_ERROR("E408");
	}
}

#define FOR_EACH_AUTOMATED_PARAM_COLLECTION_DEFINITELY_SOME_START                                                      \
	ParamCollectionSummary* summary = summaries;                                                                       \
	do {                                                                                                               \
		if (summary->containsAutomation()) {                                                                           \
			ModelStackWithParamCollection* modelStackWithParamCollection =                                             \
			    modelStack->addParamCollectionSummary(summary);

#define FOR_EACH_AUTOMATED_PARAM_COLLECTION_DEFINITELY_SOME_END                                                        \
	}                                                                                                                  \
	summary++;                                                                                                         \
	}                                                                                                                  \
	while (summary->paramCollection)                                                                                   \
		;

// ------------------------------------------------------------------------------------------------------------------------------------------------------

#define FOR_EACH_AUTOMATED_PARAM_COLLECTION_IF_ANY_START                                                               \
	ParamCollectionSummary* summary = summaries;                                                                       \
	while (summary->paramCollection) {                                                                                 \
		if (summary->containsAutomation()) {                                                                           \
			ModelStackWithParamCollection* modelStackWithParamCollection =                                             \
			    modelStack->addParamCollectionSummary(summary);

#define FOR_EACH_AUTOMATED_PARAM_COLLECTION_IF_ANY_END                                                                 \
	}                                                                                                                  \
	summary++;                                                                                                         \
	}

// You'll usually want to call mightContainAutomation() before bothering with this, to save time.
void ParamManagerForTimeline::processCurrentPos(ModelStackWithThreeMainThings* modelStack, int32_t ticksSinceLast,
                                                bool reversed, bool didPingpong, bool mayInterpolate,
                                                bool onlyUnplayed) {
	ensureSomeParamCollections(); // the walk below needs at least one

	ticksSkipped += ticksSinceLast;
	ticksTilNextEvent -= ticksSinceLast;

	if (ticksTilNextEvent > 0) {
		return;
	}
	ticksTilNextEvent = 2147483647;

	for (ParamCollectionSummary* summary = summaries; summary->paramCollection != nullptr; summary++) {
		if (onlyUnplayed && summary->paramCollection->binding() != nullptr) {
			continue; // a player steps it
		}
		if (summary->containsAutomation()) {
			auto* modelStackWithParamCollection = modelStack->addParamCollectionSummary(summary);
			// If we can't interpolate by samples then we'll interpolate by ticks instead. This has to happen *before*
			// processCurrentPos(), because that may reach a node and set up a new increment for the span we're about
			// to begin - whereas the ticks we've skipped belong to the span we've just finished. Applying them to the
			// new increment sends the value far past its target (a whole inter-node gap's worth of a few-tick ramp),
			// which for MIDI output means expression values well outside 0-127.
			if (!mayInterpolate && (summary->whichParamsAreInterpolating[0] != 0u)) {
				summary->paramCollection->tickTicks(ticksSkipped, modelStackWithParamCollection);
			}

			summary->paramCollection->processCurrentPos(modelStackWithParamCollection, ticksSkipped, reversed,
			                                            didPingpong, true);
			// Re-check after processCurrentPos(): if a node has just started some interpolation, we need to come back
			// every tick (or every few at very fast tempos) to advance it. The min below still brings us back for the
			// next node.
			if (!mayInterpolate && (summary->whichParamsAreInterpolating[0] != 0u)) {
				ticksTilNextEvent = std::min(ticksTilNextEvent,
				                             ticksTilNextTickInterpolation(playbackHandler.getTimePerInternalTick()));
			}
			ticksTilNextEvent = std::min(ticksTilNextEvent, summary->paramCollection->ticksTilNextEvent);
		}
	}

	ticksSkipped = 0;
}

bool ParamManagerForTimeline::unplayedMightContainAutomation() {
	for (ParamCollectionSummary* summary = summaries; summary->paramCollection != nullptr; summary++) {
		if (summary->paramCollection->binding() == nullptr && summary->containsAutomation()) {
			return true;
		}
	}
	return false;
}

bool ParamManagerForTimeline::unplayedInterpolating() {
	for (ParamCollectionSummary* summary = summaries; summary->paramCollection != nullptr; summary++) {
		if (summary->paramCollection->binding() == nullptr
		    && std::ranges::any_of(summary->whichParamsAreInterpolating, [](uint32_t word) { return word != 0u; })) {
			return true;
		}
	}
	return false;
}

bool ParamManagerForTimeline::unplayedExpressionAutomated() {
	if (getExpressionParamSetOffset() == 0) {
		return false;
	}
	ParamCollectionSummary* summary = getExpressionParamSetSummary();
	return summary->paramCollection != nullptr && summary->paramCollection->binding() == nullptr
	       && summary->containsAutomation();
}

void ParamManagerForTimeline::tellViewPlayedValueChanged() {
	view.notifyParamAutomationOccurred(this);
}

void ParamManagerForTimeline::expectEvent(TimelineCounter* timeline) {
	if (playbackHandler.isEitherClockActive() && (!timeline || timeline->isPlayingAutomationNow())) {
		scheduleNow();
		if (timeline) {
			timeline->expectEvent();
		}
	}
}

// Very minimal function - doesn't take a ModelStack, because we use this to decide whether we even need to create /
// populate the ModelStack.
bool ParamManagerForTimeline::mightContainAutomation() {

	ParamCollectionSummary* summary = summaries;
	while (summary->paramCollection) {
		if (summary->containsAutomation()) {
			return true;
		}
		summary++;
	}

	return false;
}

// You'll usually want to call mightContainAutomation() before bothering with this, to save time.
void ParamManagerForTimeline::setPlayPos(uint32_t pos, ModelStackWithThreeMainThings* modelStack, bool reversed) {
	ensureSomeParamCollections(); // If you're going to delete this and allow none, make sure you replace the "do" below
	                              // with its "while".

	FOR_EACH_AUTOMATED_PARAM_COLLECTION_DEFINITELY_SOME_START

	summary->paramCollection->setPlayPos(pos, modelStackWithParamCollection, reversed);

	FOR_EACH_AUTOMATED_PARAM_COLLECTION_DEFINITELY_SOME_END

	expectEvent(modelStack->getTimelineCounterAllowNull());
	ticksSkipped = 0;
}

void ParamManagerForTimeline::grabValuesFromPos(uint32_t pos, ModelStackWithThreeMainThings* modelStack) {

	ensureSomeParamCollections(); // If you're going to delete this and allow none, make sure you replace the "do" below
	                              // with its "while".

	FOR_EACH_AUTOMATED_PARAM_COLLECTION_DEFINITELY_SOME_START

	summary->paramCollection->grabValuesFromPos(pos, modelStackWithParamCollection);

	FOR_EACH_AUTOMATED_PARAM_COLLECTION_DEFINITELY_SOME_END
}

void ParamManager::notifyParamModifiedInSomeWay(const deluge::bridge::LaneTarget& lane, int32_t currentValueChanged,
                                                bool automationChanged, bool paramAutomatedNow) {
	if (automationChanged && paramAutomatedNow) {
		toForTimeline()->expectEvent(lane.timeline);
	}

	if (currentValueChanged) {
		view.notifyParamAutomationOccurred(this);
	}
}

void ParamManagerForTimeline::shiftHorizontally(ModelStackWithThreeMainThings* modelStack, int32_t amount,
                                                int32_t effectiveLength) {
	ensureSomeParamCollections(); // If you're going to delete this and allow none, make sure you replace the "do" below
	                              // with its "while".

	FOR_EACH_AUTOMATED_PARAM_COLLECTION_DEFINITELY_SOME_START

	summary->paramCollection->shiftHorizontally(modelStackWithParamCollection, amount, effectiveLength);

	FOR_EACH_AUTOMATED_PARAM_COLLECTION_DEFINITELY_SOME_END
}

void ParamManagerForTimeline::deleteAllAutomation(Action* action, ModelStackWithThreeMainThings* modelStack) {
	ensureSomeParamCollections(); // If you're going to delete this and allow none, make sure you replace the "do" below
	                              // with its "while".

	FOR_EACH_AUTOMATED_PARAM_COLLECTION_DEFINITELY_SOME_START

	summary->paramCollection->deleteAllAutomation(action, modelStackWithParamCollection);

	FOR_EACH_AUTOMATED_PARAM_COLLECTION_DEFINITELY_SOME_END
}

void ParamManagerForTimeline::trimToLength(uint32_t newLength, ModelStackWithThreeMainThings* modelStack,
                                           Action* action, bool maySetupPatching) {

	FOR_EACH_AUTOMATED_PARAM_COLLECTION_IF_ANY_START

	summary->paramCollection->trimToLength(newLength, modelStackWithParamCollection, action, maySetupPatching);

	FOR_EACH_AUTOMATED_PARAM_COLLECTION_IF_ANY_END
}

void ParamManagerForTimeline::generateRepeats(ModelStackWithThreeMainThings* modelStack, uint32_t oldLength,
                                              uint32_t newLength, bool shouldPingpong) {

	FOR_EACH_AUTOMATED_PARAM_COLLECTION_IF_ANY_START

	summary->paramCollection->generateRepeats(modelStackWithParamCollection, oldLength, newLength, shouldPingpong);

	FOR_EACH_AUTOMATED_PARAM_COLLECTION_IF_ANY_END
}

// Note: you must only call this if playbackHandler.isEitherClockActive()
void ParamManagerForTimeline::tickSamples(int32_t numSamples, ModelStackWithThreeMainThings* modelStack,
                                          bool onlyUnplayed) {
	ensureSomeParamCollections(); // If you're going to delete this and allow none, make sure you replace the "do" below
	                              // with its "while".

	// Beware - for efficiency, the caller of this sometimes pre-checks whether to even call this at all

	ParamCollectionSummary* summary = summaries;
	do {
		if (!onlyUnplayed || summary->paramCollection->binding() == nullptr) {
			auto* modelStackWithParamCollection = modelStack->addParamCollection(summary->paramCollection, summary);
			summary->paramCollection->tickSamples(numSamples, modelStackWithParamCollection);
		}
		summary++;
	} while (summary->paramCollection);
}

void ParamManagerForTimeline::nudgeAutomationHorizontallyAtPos(int32_t pos, int32_t offset, int32_t lengthBeforeLoop,
                                                               Action* action,
                                                               ModelStackWithThreeMainThings* modelStack,
                                                               bool nudgeAutomation, bool nudgeMPE,
                                                               int32_t moveMPEDataWithinRegionLength) {
	// the following code iterates through all param collections and nudges automation and MPE separately
	// automation only gets nudged if nudgeAutomation is true
	// MPE only gets nudged if nudgeMPE is true

	ParamCollectionSummary* summary = summaries;
	int32_t i = 0;
	while (summary->paramCollection) {
		ModelStackWithParamCollection* modelStackWithParamCollection =
		    modelStack->addParamCollection(summary->paramCollection, summary);

		// Special case for MPE only - not even "mono" / Clip-level expression.
		if (moveMPEDataWithinRegionLength && i == getExpressionParamSetOffset()) {
			if (nudgeMPE) {
				((ExpressionParamSet*)summary->paramCollection)
				    ->moveRegionHorizontally(modelStackWithParamCollection, pos, moveMPEDataWithinRegionLength, offset,
				                             lengthBeforeLoop, action);
			}
		}

		// Normal case (non MPE automation)
		else {
			if (nudgeAutomation) {
				summary->paramCollection->nudgeNonInterpolatingNodesAtPos(pos, offset, lengthBeforeLoop, action,
				                                                          modelStackWithParamCollection);
			}
		}
		summary++;
		i++;
	}
}

void ParamManagerForTimeline::notifyPingpongOccurred(ModelStackWithThreeMainThings* modelStack) {
	ensureSomeParamCollections(); // If you're going to delete this and allow none, make sure you replace the "do" below
	                              // with its "while".

	FOR_EACH_AUTOMATED_PARAM_COLLECTION_DEFINITELY_SOME_START
	summary->paramCollection->notifyPingpongOccurred(modelStackWithParamCollection);
	FOR_EACH_AUTOMATED_PARAM_COLLECTION_DEFINITELY_SOME_END

	scheduleNow();
}

void ParamManagerForTimeline::scheduleNow() {
	ticksTilNextEvent = 0;
	for (ParamCollectionSummary* summary = summaries; summary->paramCollection != nullptr; summary++) {
		if (deluge::players::Binding* binding = summary->paramCollection->binding()) {
			binding->schedule_all_now();
		}
	}
}

void ParamManagerForTimeline::expectNoFurtherTicks(ModelStackWithThreeMainThings* modelStack) {
	ensureSomeParamCollections(); // If you're going to delete this and allow none, make sure you replace the "do" below
	                              // with its "while".

	FOR_EACH_AUTOMATED_PARAM_COLLECTION_DEFINITELY_SOME_START

	summary->paramCollection->playbackHasEnded(modelStackWithParamCollection);

	FOR_EACH_AUTOMATED_PARAM_COLLECTION_DEFINITELY_SOME_END
}

/*
        ParamCollection** paramCollection = paramCollections;
        do {
            ModelStackWithParamCollection* modelStackWithParamCollection =
   modelStack->addParamCollection((*paramCollection));
            (*paramCollection)->
            paramCollection++;
        } while (*paramCollection);
 */
