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
#include "model/action/action.h"
#include "model/action/action_logger.h"
#include "model/clip/instrument_clip.h"
#include "model/consequence/consequence.h"
#include "model/consequence/consequence_param_change.h"
#include "model/instrument/midi_instrument.h"
#include "model/model_stack.h"
#include "model/note/note_row.h"
#include "model/song/song.h"
#include "modulation/midi/midi_param.h"
#include "modulation/midi/midi_param_collection.h"
#include "modulation/params/param_collection.h"
#include "modulation/params/param_control.h"
#include "modulation/params/param_set.h"
#include "modulation/params/tick_interpolation.h"
#include "modulation/patch/patch_cable_set.h"
#include "playback/playback_handler.h"
#include <algorithm>
#include <array>
#include <cstddef>
#include <new>
#include <span>
#include <utility>

ParamManager::ParamManager() {
	summaries[0] = {0};
	summaries[1] = {0};
	summaries[2] = {0};
	summaries[3] = {0};
	summaries[4] = {0};
	expressionParamSetOffset = 0;

	resonanceBackwardsCompatibilityProcessed = false;
}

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

namespace {
// Offsets of collections sharing an allocation.
constexpr uint32_t alignCollection(uint32_t size) {
	return (size + alignof(std::max_align_t) - 1) & ~(alignof(std::max_align_t) - 1);
}

// Whether a block of size bytes fits the allocator's class of classBytes, which holds 8 bytes fewer after its header
// (MemoryRegion::padSize()). The sizes are the Deluge's, whose pointers are 4 bytes: a 64-bit build's are bigger.
constexpr bool fitsClass(uint32_t size, uint32_t classBytes) {
	return sizeof(void*) != 4 || size + 8 <= classBytes;
}

constexpr int32_t kKitSequencerParams = deluge::modulation::params::SEQUENCER_KIT_NUM_PARAMS;
// An unpatched set with its resolved values following it
constexpr uint32_t kUnpatchedBytes = sizeof(UnpatchedParamSet) + UnpatchedParamSet::kResolvedBytes;
constexpr uint32_t kUnpatchedSequencerOffset = alignCollection(kUnpatchedBytes);
static_assert(fitsClass(kUnpatchedSequencerOffset + SequencerParamSet::bytesWithoutClipValuesFor(kKitSequencerParams),
                        1024),
              "A kit's unpatched and sequencer collections must fit a 1 KB block");
static_assert(fitsClass(SequencerParamSet::clipValuesBytesFor(kKitSequencerParams), 256),
              "A kit's sequencer clip values must fit a 256-byte block");
} // namespace

// The setups run only when something is loaded or made (from the card, a UI action or start-up), never while rendering,
// so they live in SDRAM.
PLACE_SDRAM_TEXT Error ParamManager::setupMIDI() {
	// The MIDI and sequencer collections share one allocation, as a sound's main collections do.
	constexpr uint32_t sequencer_offset = alignCollection(sizeof(MIDIParamCollection));
	// A MIDI or CV clip's sequencer collection has no parameters yet.
	constexpr int32_t num_sequencer_params = 0;
	auto* memory = static_cast<char*>(GeneralMemoryAllocator::get().allocMaxSpeed(
	    sequencer_offset + SequencerParamSet::bytesFor(num_sequencer_params)));
	if (!memory) {
		return Error::INSUFFICIENT_RAM;
	}

	destructAndForgetMainParamCollections(); // Don't leak a previous setup. Leaves any expression params in slot 0
	summaries[2] = summaries[0];             // Shuffle the expression params over.
	summaries[0].paramCollection = new (memory) MIDIParamCollection(&summaries[0]);
	// NOLINTNEXTLINE(cppcoreguidelines-owning-memory)
	summaries[1].paramCollection =
	    new (memory + sequencer_offset) SequencerParamSet(&summaries[1], num_sequencer_params);
	expressionParamSetOffset = 2;
	countParamCollections();
	return Error::NONE;
}

PLACE_SDRAM_TEXT Error ParamManager::setupUnpatched() {
	return setupUnpatched(false);
}

PLACE_SDRAM_TEXT Error ParamManager::setupUnpatchedWithSequencer() {
	return setupUnpatched(true);
}

PLACE_SDRAM_TEXT Error ParamManager::setupUnpatched(bool withSequencer) {
	// The set's resolved values follow it, and any sequencer collection follows them, in a block in the 1 KB class. The
	// sequencer collection's clip values take a block of their own, in the 256-byte class.
	auto* memory = static_cast<char*>(GeneralMemoryAllocator::get().allocMaxSpeed(
	    withSequencer ? kUnpatchedSequencerOffset + SequencerParamSet::bytesWithoutClipValuesFor(kKitSequencerParams)
	                  : kUnpatchedBytes));
	if (memory == nullptr) {
		return Error::INSUFFICIENT_RAM;
	}
	void* clip_values = nullptr;
	if (withSequencer) {
		clip_values =
		    GeneralMemoryAllocator::get().allocMaxSpeed(SequencerParamSet::clipValuesBytesFor(kKitSequencerParams));
		if (clip_values == nullptr) {
			delugeDealloc(memory);
			return Error::INSUFFICIENT_RAM;
		}
	}

	destructAndForgetMainParamCollections(); // Don't leak a previous setup. Leaves any expression params in slot 0
	int32_t offset = withSequencer ? 2 : 1;
	summaries[offset] = summaries[0]; // Shuffle the expression params over, rather than overwriting them
	// ParamManager owns these placement-constructed collections and destroys them before deallocation.
	// NOLINTNEXTLINE(cppcoreguidelines-owning-memory)
	summaries[0].paramCollection = new (memory) UnpatchedParamSet(&summaries[0]);
	if (withSequencer) {
		// NOLINTNEXTLINE(cppcoreguidelines-owning-memory)
		summaries[1].paramCollection =
		    new (memory + kUnpatchedSequencerOffset) SequencerParamSet(&summaries[1], kKitSequencerParams, clip_values);
	}
	expressionParamSetOffset = offset;
	countParamCollections();
	return Error::NONE;
}

PLACE_SDRAM_TEXT Error ParamManager::setupWithPatching() {
	// The main collections are always allocated, moved and freed together, so they share one
	// allocation: one block in the allocator's size classes rather than three.
	constexpr uint32_t patched_offset = alignCollection(sizeof(UnpatchedParamSet) + UnpatchedParamSet::kResolvedBytes);
	constexpr uint32_t patch_cables_offset = patched_offset + alignCollection(sizeof(PatchedParamSet));
	constexpr uint32_t sequencer_offset = patch_cables_offset + alignCollection(sizeof(PatchCableSet));
	constexpr uint32_t size =
	    sequencer_offset + SequencerParamSet::bytesFor(deluge::modulation::params::SEQUENCER_SOUND_NUM_PARAMS);
	static_assert(fitsClass(size, 4096), "A sound's collections must fit a 4 KB block");
	auto* memory = static_cast<char*>(GeneralMemoryAllocator::get().allocMaxSpeed(size));
	if (memory == nullptr) {
		return Error::INSUFFICIENT_RAM;
	}
	void* memory_unpatched = memory;
	void* memory_patched = memory + patched_offset;
	void* memory_patch_cables = memory + patch_cables_offset;
	void* memory_sequencer = memory + sequencer_offset;

	destructAndForgetMainParamCollections(); // Don't leak a previous setup. Leaves any expression params in slot 0
	summaries[4] = summaries[0];             // Shuffle the expression params over, rather than overwriting them
	// ParamManager owns these placement-constructed collections and destroys them before deallocation.
	// NOLINTNEXTLINE(cppcoreguidelines-owning-memory)
	summaries[0].paramCollection = new (memory_unpatched) UnpatchedParamSet(&summaries[0]);
	// NOLINTNEXTLINE(cppcoreguidelines-owning-memory)
	summaries[1].paramCollection = new (memory_patched) PatchedParamSet(&summaries[1]);
	// NOLINTNEXTLINE(cppcoreguidelines-owning-memory)
	summaries[2].paramCollection = new (memory_patch_cables) PatchCableSet(&summaries[2]);
	// NOLINTNEXTLINE(cppcoreguidelines-owning-memory)
	summaries[3].paramCollection =
	    new (memory_sequencer) SequencerParamSet(&summaries[3], deluge::modulation::params::SEQUENCER_SOUND_NUM_PARAMS);
	expressionParamSetOffset = 4;
	countParamCollections();
	return Error::NONE;
}

// Make sure other isn't NULL before you call this, you muppet.
void ParamManager::stealParamCollectionsFrom(ParamManager* other, bool stealExpressionParams) {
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
	releaseMainParamCollections();
	for (int32_t i = 0; i < mpeParamsOffsetHere; i++) {
		summaries[i] = ParamCollectionSummary{};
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

	int32_t i = 0;
	for (; i < stopAtOther; i++) {
		summaries[i] = other->summaries[i];
		other->summaries[i] = {0};
	}
	if (hereMpeParamsOrNull.paramCollection) {
		summaries[i++] = hereMpeParamsOrNull;
	}
	for (; i < PARAM_COLLECTIONS_STORAGE_NUM; i++) {
		summaries[i] = {0};
	}
	expressionParamSetOffset = mpeParamsOffsetOther;
	countParamCollections();

	// Other keeps its expression params, if it had them and we didn't take them
	ParamCollectionSummary otherLeft{};
	if (stopAtOther == mpeParamsOffsetOther) {
		otherLeft = other->summaries[mpeParamsOffsetOther];
	}
	for (auto& summary : other->summaries) {
		summary = {0};
	}
	other->summaries[0] = otherLeft;
	other->expressionParamSetOffset = 0;
	other->countParamCollections();
}

// Making an overdub clip at a loop point calls this (InstrumentClip::cloneAsNewOverdub()), so it and the
// beenCloned() functions it calls stay in internal RAM.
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

	// The main collections share one allocation, as when set up; expression params have their own.
	ParamCollectionSummary const* other_main_end = &other->summaries[other->expressionParamSetOffset];
	// Storage a collection keeps in a block of its own comes first, so failing to get it allocates nothing else.
	std::array<void*, PARAM_COLLECTIONS_STORAGE_NUM> separate{};
	auto free_separate = [&] {
		for (void*& block : separate) {
			if (block != nullptr) {
				delugeDealloc(block);
				block = nullptr;
			}
		}
	};
	for (auto const* summary = otherSummary; summary != otherStopAt; summary++) {
		uint32_t size = summary->paramCollection->separateStorageSize();
		auto& block = separate.at(summary - other->summaries);
		if (size != 0) {
			block = GeneralMemoryAllocator::get().allocMaxSpeed(size);
			if (block == nullptr) {
				free_separate();
				if (this == other) {
					for (auto& own : summaries) {
						own = ParamCollectionSummary{};
					}
					expressionParamSetOffset = 0;
					countParamCollections();
				}
				return Error::INSUFFICIENT_RAM;
			}
		}
	}
	uint32_t main_size = 0;
	for (auto const* summary = otherSummary; summary != other_main_end; summary++) {
		main_size += alignCollection(summary->paramCollection->objectSize);
	}
	char* main_memory = nullptr;
	while (otherSummary != otherStopAt) {
		// To cut corners, we store this currently blank/undefined memory in our array of type ParamCollectionSummary
		if (otherSummary == other_main_end) {
			newSummary->paramCollection = static_cast<ParamCollection*>(
			    GeneralMemoryAllocator::get().allocMaxSpeed(otherSummary->paramCollection->objectSize));
		}
		else {
			if (main_memory == nullptr) {
				main_memory = static_cast<char*>(GeneralMemoryAllocator::get().allocMaxSpeed(main_size));
				main_size = 0;
			}
			newSummary->paramCollection = nullptr;
			if (main_memory != nullptr) {
				// The collection is constructed in its part of the shared block.
				// NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
				newSummary->paramCollection = reinterpret_cast<ParamCollection*>(main_memory + main_size);
			}
			main_size += alignCollection(otherSummary->paramCollection->objectSize);
		}

		// If that failed, deallocate the previous memory
		if (!newSummary->paramCollection) {
			if (main_memory != nullptr) {
				delugeDealloc(main_memory);
			}
			free_separate();

			if (this == other) {
				// beenCloned() runs on a shallow copy of a NoteRow, so none of these pointers - expression included -
				// belong to us yet. Keeping any of them would free the original's collections when we're destructed.
				for (auto& summary : summaries) {
					summary = {0};
				}
				expressionParamSetOffset = 0;
				countParamCollections();
			}
			// Otherwise leave our existing collections untouched, rather than forgetting (and leaking) them
			return Error::INSUFFICIENT_RAM;
		}

		newSummary++;
		otherSummary++;
	}

	// Now the memories have been allocated, go through and do the cloning
	newSummary = newSummaries;
	otherSummary = other->summaries;
	while (otherSummary != otherStopAt) {

		memcpy(newSummary->paramCollection, otherSummary->paramCollection, otherSummary->paramCollection->objectSize);
		if (void* block = separate.at(otherSummary - other->summaries); block != nullptr) {
			newSummary->paramCollection->adoptSeparateStorage(block);
		}

		newSummary->paramCollection->beenCloned(
		    copyAutomation, reverseDirectionWithLength); // Ignore error - just means automation doesn't get cloned.

		newSummary->cloneFlagsFrom(otherSummary);

		newSummary++;
		otherSummary++;
	}

	// Paul: If we move allocation position of the same clip mpe data was allocated above and doesn't require special
	// treatment
	if (this != other && mpeParamsOrNullHere.paramCollection) {
		*newSummary++ = mpeParamsOrNullHere;
	}
	ParamCollectionSummary const* const newSummariesEnd = newSummary;

	// Any main collections we already owned are about to be overwritten - free them (keeping our expression params,
	// which were captured above). When cloning from self, the pointers aren't ours to free.
	if (this != other) {
		destructAndForgetMainParamCollections();
	}

	// And finally, copy the pointers and flags from newSummaries to our permanent summaries array.
	ParamCollectionSummary* destSummaries = summaries;
	for (newSummary = newSummaries; newSummary != newSummariesEnd; newSummary++) {
		*destSummaries++ = *newSummary;
	}
	// Clear the slots after them, including any left from a previous, longer layout
	for (; destSummaries != &summaries[PARAM_COLLECTIONS_STORAGE_NUM]; destSummaries++) {
		*destSummaries = {0};
	}

	expressionParamSetOffset = other->expressionParamSetOffset;
	countParamCollections();

	return Error::NONE;
}

// This is only called once - for NoteRows after cloning an InstrumentClip.
Error ParamManager::beenCloned(int32_t reverseDirectionWithLength) {
	return cloneParamCollectionsFrom(this, true, true, reverseDirectionWithLength); // *Does* clone expression params
}

// Does *not* forget MPE params
void ParamManager::forgetParamCollections() {
	// Copy the whole summary, not just the pointer - otherwise the expression set inherits the automated/interpolating
	// flags of whatever main collection was in slot 0, and FOR_EACH_FLAGGED_PARAM would index past its params
	summaries[0] = *getExpressionParamSetSummary();
	summaries[1] = {0};
	expressionParamSetOffset = 0;
	summaries[2] = {0};
	summaries[3] = {0};
	summaries[4] = {0};
	countParamCollections();
}

// This one deletes MPE params too
void ParamManager::destructAndForgetParamCollections() {
	releaseMainParamCollections();
	ParamCollection* expression = summaries[expressionParamSetOffset].paramCollection;
	if (expression != nullptr) {
		expression->~ParamCollection();
		delugeDealloc(expression);
	}

	for (auto& summary : summaries) {
		summary = {0};
	}
	expressionParamSetOffset = 0;
	numParamCollections_ = 0;
}

// The main collections share the allocation that starts with the first of them.
void ParamManager::releaseMainParamCollections() {
	for (int32_t i = 0; i < expressionParamSetOffset; i++) {
		if (summaries[i].paramCollection) {
			summaries[i].paramCollection->~ParamCollection();
		}
	}
	if (expressionParamSetOffset > 0 && summaries[0].paramCollection != nullptr) {
		delugeDealloc(summaries[0].paramCollection);
	}
}

void ParamManager::destructAndForgetMainParamCollections() {
	releaseMainParamCollections();
	forgetParamCollections(); // Shuffles any expression params down to the start
}

// Returns whether there is one / one could be created.
bool ParamManager::ensureExpressionParamSetExists(bool forDrum) {
	int32_t offset = getExpressionParamSetOffset();
	if (!summaries[offset].paramCollection) {

		void* memory = GeneralMemoryAllocator::get().allocMaxSpeed(sizeof(ExpressionParamSet));
		if (!memory) {
			return false;
		}

		summaries[offset].paramCollection = new (memory) ExpressionParamSet(&summaries[offset], forDrum);
		countParamCollections();
	}
	return true;
}

ParamCollectionSummary* ParamManager::getSequencerParamSetSummary() {
	if (expressionParamSetOffset == 0) {
		return nullptr;
	}
	ParamCollectionSummary* last = &summaries[expressionParamSetOffset - 1];
	return last->paramCollection->getParamKind() == deluge::modulation::params::Kind::SEQUENCER ? last : nullptr;
}

SequencerParamSet* ParamManager::getSequencerParamSet() {
	ParamCollectionSummary* summary = getSequencerParamSetSummary();
	return summary != nullptr ? static_cast<SequencerParamSet*>(summary->paramCollection) : nullptr;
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
	ParamCollectionSummary* const summariesEnd = paramCollectionsEnd();                                                \
	do {                                                                                                               \
		if (summary->containsAutomation()) {                                                                           \
			ModelStackWithParamCollection* modelStackWithParamCollection =                                             \
			    modelStack->addParamCollectionSummary(summary);

#define FOR_EACH_AUTOMATED_PARAM_COLLECTION_DEFINITELY_SOME_END                                                        \
	}                                                                                                                  \
	summary++;                                                                                                         \
	}                                                                                                                  \
	while (summary != summariesEnd)                                                                                    \
		;

// ------------------------------------------------------------------------------------------------------------------------------------------------------

#define FOR_EACH_AUTOMATED_PARAM_COLLECTION_IF_ANY_START                                                               \
	ParamCollectionSummary* summary = summaries;                                                                       \
	ParamCollectionSummary* const summariesEnd = paramCollectionsEnd();                                                \
	while (summary != summariesEnd) {                                                                                  \
		if (summary->containsAutomation()) {                                                                           \
			ModelStackWithParamCollection* modelStackWithParamCollection =                                             \
			    modelStack->addParamCollectionSummary(summary);

#define FOR_EACH_AUTOMATED_PARAM_COLLECTION_IF_ANY_END                                                                 \
	}                                                                                                                  \
	summary++;                                                                                                         \
	}

// You'll usually want to call mightContainAutomation() before bothering with this, to save time.
void ParamManagerForTimeline::processCurrentPos(ModelStackWithThreeMainThings* modelStack, int32_t ticksSinceLast,
                                                bool reversed, bool didPingpong, bool mayInterpolate) {

	ensureSomeParamCollections(); // If you're going to delete this and allow none, make sure you replace the "do" below
	                              // with its "while".

	ticksSkipped += ticksSinceLast;
	ticksTilNextEvent -= ticksSinceLast;

	if (ticksTilNextEvent <= 0) {

		ticksTilNextEvent = 2147483647;

		FOR_EACH_AUTOMATED_PARAM_COLLECTION_DEFINITELY_SOME_START

		// If we can't interpolate by samples then we'll interpolate by ticks instead. This has to happen *before*
		// processCurrentPos(), because that may reach a node and set up a new increment for the span we're about to
		// begin - whereas the ticks we've skipped belong to the span we've just finished. Applying them to the new
		// increment sends the value far past its target (a whole inter-node gap's worth of a few-tick ramp), which for
		// MIDI output means expression values well outside 0-127.
		if (!mayInterpolate && (summary->whichParamsAreInterpolating[0] != 0u)) {
			summary->paramCollection->tickTicks(ticksSkipped, modelStackWithParamCollection);
		}

		summary->paramCollection->processCurrentPos(modelStackWithParamCollection, ticksSkipped, reversed, didPingpong,
		                                            true);
		// Re-check after processCurrentPos(): if a node has just started some interpolation, we need to come back every
		// tick (or every few at very fast tempos) to advance it. The min below still brings us back for the next node.
		if (!mayInterpolate && (summary->whichParamsAreInterpolating[0] != 0u)) {
			ticksTilNextEvent =
			    std::min(ticksTilNextEvent, ticksTilNextTickInterpolation(playbackHandler.getTimePerInternalTick()));
		}
		ticksTilNextEvent = std::min(ticksTilNextEvent, summary->paramCollection->ticksTilNextEvent);

		FOR_EACH_AUTOMATED_PARAM_COLLECTION_DEFINITELY_SOME_END

		ticksSkipped = 0;
	}
}

void ParamManagerForTimeline::expectEvent(ModelStackWithThreeMainThings const* modelStack) {
	TimelineCounter* timelineCounter = modelStack->getTimelineCounterAllowNull();
	if (playbackHandler.isEitherClockActive() && (!timelineCounter || timelineCounter->isPlayingAutomationNow())) {
		ticksTilNextEvent = 0;
		if (timelineCounter) {
			timelineCounter->expectEvent();
		}
	}
}

// Very minimal function - doesn't take a ModelStack, because we use this to decide whether we even need to create /
// populate the ModelStack.
bool ParamManagerForTimeline::mightContainAutomation() {

	for (ParamCollectionSummary* summary = summaries; summary != paramCollectionsEnd(); summary++) {
		if (summary->containsAutomation()) {
			return true;
		}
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

	expectEvent(modelStack);
	ticksSkipped = 0;
}

void ParamManagerForTimeline::grabValuesFromPos(uint32_t pos, ModelStackWithThreeMainThings* modelStack) {

	ensureSomeParamCollections(); // If you're going to delete this and allow none, make sure you replace the "do" below
	                              // with its "while".

	FOR_EACH_AUTOMATED_PARAM_COLLECTION_DEFINITELY_SOME_START

	summary->paramCollection->grabValuesFromPos(pos, modelStackWithParamCollection);

	FOR_EACH_AUTOMATED_PARAM_COLLECTION_DEFINITELY_SOME_END
}

void ParamManager::notifyParamModifiedInSomeWay(ModelStackWithAutoParam const* modelStack, int32_t currentValueChanged,
                                                bool automationChanged, bool paramAutomatedNow) {
	if (automationChanged && paramAutomatedNow) {
		toForTimeline()->expectEvent(modelStack);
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

void ParamManagerForTimeline::appendParamManager(ModelStackWithThreeMainThings* modelStack,
                                                 ModelStackWithThreeMainThings* otherModelStack, int32_t oldLength,
                                                 int32_t reverseThisRepeatWithLength, bool pingpongingGenerally) {
	ensureSomeParamCollections(); // If you're going to delete this and allow none, make sure you replace the "do" below
	                              // with its "while".
	otherModelStack->paramManager->toForTimeline()
	    ->ensureSomeParamCollections(); // If you're going to delete this and allow none, make sure you replace the "do"
	                                    // below with its "while".

	ParamCollectionSummary* otherSummary = otherModelStack->paramManager->summaries;
	FOR_EACH_AUTOMATED_PARAM_COLLECTION_DEFINITELY_SOME_START

	ModelStackWithParamCollection* otherModelStackWithParamCollection =
	    otherModelStack->addParamCollectionSummary(otherSummary);
	summary->paramCollection->appendParamCollection(modelStackWithParamCollection, otherModelStackWithParamCollection,
	                                                oldLength, reverseThisRepeatWithLength, pingpongingGenerally);
}
summary++;
otherSummary++;
}
while (summary != summariesEnd)
	;

ticksTilNextEvent = 0; // Should probably really call expectEvent(), but we're only called when a tick is just about to
                       // happen anyway, so shouldn't matter
}

// Note: you must only call this if playbackHandler.isEitherClockActive()
void ParamManagerForTimeline::tickSamples(int32_t numSamples, ModelStackWithThreeMainThings* modelStack) {
	ensureSomeParamCollections(); // If you're going to delete this and allow none, make sure you replace the "do" below
	                              // with its "while".

	// Beware - for efficiency, the caller of this sometimes pre-checks whether to even call this at all

	ParamCollectionSummary* summary = summaries;
	ParamCollectionSummary* const summariesEnd = paramCollectionsEnd();
	do {
		ModelStackWithParamCollection* modelStackWithParamCollection =
		    modelStack->addParamCollection(summary->paramCollection, summary);
		summary->paramCollection->tickSamples(numSamples, modelStackWithParamCollection);
		summary++;
	} while (summary != summariesEnd);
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
	ParamCollectionSummary* const summariesEnd = paramCollectionsEnd();
	int32_t i = 0;
	while (summary != summariesEnd) {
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

	ticksTilNextEvent = 0;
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

namespace {
// Announce a value the reset changed. An inactive MIDI clip bypasses MIDIParamCollection's notification, which
// would send its value to the output.
PLACE_SDRAM_TEXT void notifyResetValue(ParamCollection* collection, ModelStackWithAutoParam* stack, int32_t old_value,
                                       bool automated) {
	if (collection->getParamKind() == deluge::modulation::params::Kind::MIDI && stack->timelineCounterIsSet()
	    && !static_cast<Clip*>(stack->getTimelineCounter())->isActiveOnOutput()) {
		collection->ParamCollection::notifyParamValueModified(stack, old_value, stack->autoParam->getCurrentValue(),
		                                                      false, automated, automated);
	}
	else {
		collection->notifyParamModifiedInSomeWay(stack, old_value, false, automated, automated);
	}
}

// The cable of a route, or nullptr if the set doesn't have it.
PLACE_SDRAM_TEXT PatchCable* findRouteCable(PatchCableSet* cables, int32_t id) {
	PatchSource source = PatchSource::NOT_AVAILABLE;
	ParamDescriptor destination;
	PatchCableSet::dissectParamId(id, &destination, &source);
	uint8_t c = cables->getPatchCableIndex(source, destination);
	return c != 255 ? &cables->patchCables[c] : nullptr;
}

// What a parameter's clip value record can't restore: whether the reset created a patch route or MIDI CC, so undo
// deletes it again and redo creates it, with the polarity the reset gave it, or a zero-strength route the reset
// deleted, which the value record, newer and so undone first, recreates but deletes again restoring its zero.
class ConsequenceResetEntry final : public Consequence {
public:
	ConsequenceResetEntry(ModelStackWithParamId const* model_stack, bool created, Polarity polarity)
	    : created_(created), polarity_(polarity) {
		type = RESET_PARAM_ENTRY;
		memcpy(model_stack_memory_.data(), model_stack, sizeof(ModelStackWithParamId));
		NoteRow* note_row = model_stack->getNoteRowAllowNull();
		belongs_to_note_row_ = note_row != nullptr && model_stack->paramManager == &note_row->paramManager;
	}
	PLACE_SDRAM_TEXT Error revert(TimeType time, ModelStack* /*modelStack*/) override {
		// NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
		auto* recorded = reinterpret_cast<ModelStackWithParamId*>(model_stack_memory_.data());
		if (belongs_to_note_row_ && !ConsequenceParamChange::refreshNoteRowPointers(*recorded)) {
			return Error::NONE; // The NoteRow is gone, and these params with it
		}
		// Recreating a route sets up patching, which writes other cables' IDs onto the stack it's given. Work on
		// a copy, so the recorded route stays the one the next undo or redo acts on.
		auto memory = model_stack_memory_;
		// NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
		auto* stack = reinterpret_cast<ModelStackWithParamId*>(memory.data());
		auto* collection = stack->paramCollection;
		bool cable = collection->getParamKind() == deluge::modulation::params::Kind::PATCH_CABLE;
		if (!created_) {
			if (time == BEFORE && cable) {
				// The value record, undone first, recreates the route, but restoring one without automation, offset or
				// baseline deletes it again. The clip had it, at zero strength, so it comes back.
				if (collection->getClipValueStorage(stack->paramId) == nullptr
				    && collection->getAutoParamFromId(stack, true)->autoParam == nullptr) {
					return Error::INSUFFICIENT_RAM;
				}
				setPolarity(static_cast<PatchCableSet*>(collection), stack->paramId);
			}
			return Error::NONE;
		}
		if (!applied_) {
			return Error::NONE;
		}
		if (time == BEFORE) {
			if (!cable) {
				static_cast<MIDIParamCollection*>(collection)->deleteParam(stack->paramId);
			}
			else if (!static_cast<PatchCableSet*>(collection)->deleteRoute(stack, stack->paramId)) {
				return Error::INSUFFICIENT_RAM;
			}
			return Error::NONE;
		}
		auto* param_stack = collection->getAutoParamFromId(stack, true);
		if (param_stack->autoParam == nullptr) {
			return Error::INSUFFICIENT_RAM;
		}
		// The reset recreated it at its baseline.
		ClipParamValue* scalar = collection->getClipValueStorage(param_stack->paramId);
		scalar->setValue(scalar->getPresetValue());
		if (cable) {
			setPolarity(static_cast<PatchCableSet*>(collection), param_stack->paramId);
		}
		notifyResetValue(collection, param_stack, 0, false);
		return Error::NONE;
	}

	[[nodiscard]] bool records(ParamCollection const* collection, int32_t id) const {
		// NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
		auto const* stack = reinterpret_cast<ModelStackWithParamId const*>(model_stack_memory_.data());
		return stack->paramCollection == collection && stack->paramId == id;
	}
	// The reset created the parameter it plans to create, so undo deletes it and redo creates it again. A reset
	// which failed before then never created it, which undo and redo leave alone.
	void createdBy(PatchCableSet* cables) {
		applied_ = true;
		if (cables != nullptr) {
			// NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
			setPolarity(cables, reinterpret_cast<ModelStackWithParamId const*>(model_stack_memory_.data())->paramId);
		}
	}

	// A route the reset created: undo deletes it, freeing its slot, and redo creates it again, needing one, each
	// rebuilding its set's patching. A MIDI CC the reset created: redo needs room for it in the clip's CC array,
	// which undo deleting its only CC frees.
	PLACE_SDRAM_TEXT Error reservePatching(TimeType time, ModelStack* modelStack,
	                                       PatchingReservation& reservation) override {
		// NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
		auto* recorded = reinterpret_cast<ModelStackWithParamId*>(model_stack_memory_.data());
		// A row not found may be in a backup which the action gives back to it first.
		if (!created_ || !applied_
		    || (belongs_to_note_row_ && !ConsequenceParamChange::refreshNoteRowPointers(*recorded)
		        && !ConsequenceParamChange::isBackedUp(modelStack->song, recorded->paramCollection))) {
			return Error::NONE;
		}
		auto* collection = recorded->paramCollection;
		if (collection->getParamKind() == deluge::modulation::params::Kind::MIDI) {
			return time == BEFORE || reserveMidiCcs(static_cast<MIDIParamCollection*>(collection))
			           ? Error::NONE
			           : Error::INSUFFICIENT_RAM;
		}
		if (collection->getParamKind() != deluge::modulation::params::Kind::PATCH_CABLE) {
			return Error::NONE;
		}
		auto* cables = static_cast<PatchCableSet*>(collection);
		if (time == BEFORE) {
			bool reserved = cables->getClipValueStorage(recorded->paramId) == nullptr ? reservation.add(cables)
			                                                                          : reservation.removeRoute(cables);
			return reserved ? Error::NONE : Error::INSUFFICIENT_RAM;
		}
		return cables->getClipValueStorage(recorded->paramId) != nullptr ? Error::NONE : reservation.addRoute(cables);
	}

private:
	// Room for every CC of the collection which this and the later entries of the action create again, so the
	// first of them to reserve makes room for all.
	PLACE_SDRAM_TEXT bool reserveMidiCcs(MIDIParamCollection* ccs) const {
		int32_t missing = 0;
		for (Consequence const* cons = this; cons != nullptr; cons = cons->next) {
			if (cons->type != RESET_PARAM_ENTRY) {
				continue;
			}
			auto const* entry = static_cast<ConsequenceResetEntry const*>(cons);
			// NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
			auto const* stack = reinterpret_cast<ModelStackWithParamId const*>(entry->model_stack_memory_.data());
			missing += static_cast<int32_t>(entry->created_ && entry->applied_ && stack->paramCollection == ccs
			                                && ccs->getClipValueStorage(stack->paramId) == nullptr);
		}
		return missing == 0 || ccs->params.reserve(missing);
	}
	PLACE_SDRAM_TEXT void setPolarity(PatchCableSet* cables, int32_t id) const {
		PatchCable* cable = findRouteCable(cables, id);
		if (cable != nullptr && PatchCable::hasPolarity(cable->from)) {
			// Setting the polarity updates what rendering reads, so no patching setup is needed.
			cable->polarity = polarity_;
		}
	}

	alignas(ModelStackWithParamId) std::array<char, MODEL_STACK_MAX_SIZE> model_stack_memory_{};
	bool created_;
	bool applied_ = false;
	Polarity polarity_;
	bool belongs_to_note_row_;
};

// The polarity a reset gives a route it creates: the preset's, or the default if the preset's isn't known.
PLACE_SDRAM_TEXT Polarity createdPolarity(ModelStackWithThreeMainThings const* model_stack, ParamCollection* collection,
                                          int32_t id) {
	if (collection->getParamKind() != deluge::modulation::params::Kind::PATCH_CABLE) {
		return Polarity::BIPOLAR;
	}
	PatchSource source = PatchSource::NOT_AVAILABLE;
	ParamDescriptor destination;
	PatchCableSet::dissectParamId(id, &destination, &source);
	return static_cast<ModControllableAudio*>(model_stack->modControllable)
	    ->getPresetPatchCableValues()
	    .polarity(id)
	    .value_or(PatchCable::getDefaultPolarity(source));
}

// Marks the entry recorded for a parameter the reset planned to create as created, giving a route its polarity.
PLACE_SDRAM_TEXT void createdResetEntry(Action& action, ParamCollection* collection, int32_t id) {
	for (auto* cons = action.firstConsequence; cons != nullptr; cons = cons->next) {
		if (cons->type == Consequence::RESET_PARAM_ENTRY
		    && static_cast<ConsequenceResetEntry*>(cons)->records(collection, id)) {
			static_cast<ConsequenceResetEntry*>(cons)->createdBy(
			    collection->getParamKind() == deluge::modulation::params::Kind::PATCH_CABLE
			        ? static_cast<PatchCableSet*>(collection)
			        : nullptr);
			return;
		}
	}
}

PLACE_SDRAM_TEXT Error recordResetEntry(Action& action, ModelStackWithParamId const* stack, bool created,
                                        Polarity polarity) {
	void* memory = GeneralMemoryAllocator::get().allocLowSpeed(sizeof(ConsequenceResetEntry));
	if (memory == nullptr) {
		return Error::INSUFFICIENT_RAM;
	}
	// Ownership passes to the action, which destroys and deallocates the consequence.
	// NOLINTNEXTLINE(cppcoreguidelines-owning-memory)
	action.addConsequence(new (memory) ConsequenceResetEntry(stack, created, polarity));
	return Error::NONE;
}

// Record a parameter's clip value before the reset changes it. The reset changes the clip value alone, leaving any
// curve as it is, so no copy of its nodes is needed. Like the reset, its undo and redo don't transmit an inactive MIDI
// clip's values.
PLACE_SDRAM_TEXT Error recordResetValue(Action& action, ModelStackWithAutoParam* stack) {
	return action.recordClipValueChange(stack, true) ? Error::NONE : Error::INSUFFICIENT_RAM;
}

// Restore the clip scalar directly rather than through the recording-sensitive control setter,
// so reset applies even while recording or playing. Absolute automation keeps its values.
PLACE_SDRAM_TEXT void restoreClipValueToPreset(ParamCollection* collection, ModelStackWithAutoParam* stack,
                                               ClipParamValue& scalar, int32_t id, bool automated) {
	if (automated && deluge::modulation::params::hasAbsoluteAutomation(collection->getParamKind(), id)) {
		stack->autoParam->setClipValueKeepingCurve(scalar.getPresetValue());
	}
	else {
		scalar.setValue(scalar.getPresetValue());
	}
}

// Whether a reset changes this parameter: one with an offset, or a missing route or CC it recreates. An unoffset
// route at a zero baseline is deleted, unless automation keeps it.
PLACE_SDRAM_TEXT bool resetChangesParameter(ParamCollection* collection, ClipParamValue* scalar, int32_t id,
                                            bool create) {
	if (scalar == nullptr) {
		return create;
	}
	if (scalar->getOffset() != 0) {
		return true;
	}
	if (collection->getParamKind() != deluge::modulation::params::Kind::PATCH_CABLE || scalar->getPresetValue() != 0) {
		return false;
	}
	AutoParam* param = static_cast<PatchCableSet*>(collection)->getParam(id);
	return param == nullptr || !param->isAutomated();
}

PLACE_SDRAM_TEXT Error resetParameterValue(ParamCollection* collection, ParamCollectionSummary* summary,
                                           ModelStackWithThreeMainThings* model_stack, int32_t id, bool create,
                                           Action& action, bool apply, bool& changed) {
	auto* scalar = collection->getClipValueStorage(id);
	bool existed = scalar != nullptr;
	if (!resetChangesParameter(collection, scalar, id, create)) {
		return Error::NONE;
	}
	if (!apply) {
		// Record everything undo needs before anything changes, so a reset which couldn't be undone is refused.
		auto* id_stack = model_stack->addParamCollectionAndId(collection, summary, id);
		if (!existed) {
			// A recreated parameter starts at its reset value, so only its creation needs undoing.
			return recordResetEntry(action, id_stack, true, createdPolarity(model_stack, collection, id));
		}
		auto* stack = collection->getAutoParamFromId(id_stack, false);
		if (stack->autoParam == nullptr) {
			return Error::NONE;
		}
		// An unautomated route with a zero baseline is deleted. The value record recreates it with its polarity, but
		// one at zero strength is deleted again restoring it, so the entry brings that back.
		if (collection->getParamKind() == deluge::modulation::params::Kind::PATCH_CABLE
		    && !stack->autoParam->isAutomated() && scalar->getPresetValue() == 0 && scalar->getUnclampedValue() == 0) {
			Error error = recordResetEntry(action, stack, false,
			                               findRouteCable(static_cast<PatchCableSet*>(collection), id)->polarity);
			if (error != Error::NONE) {
				return error;
			}
		}
		return recordResetValue(action, stack);
	}
	auto* stack = collection->getAutoParamFromId(model_stack->addParamCollectionAndId(collection, summary, id), create);
	if (stack->autoParam == nullptr) {
		if (!create) {
			return Error::NONE;
		}
		bool full = collection->getParamKind() == deluge::modulation::params::Kind::PATCH_CABLE
		            && static_cast<PatchCableSet*>(collection)->numPatchCables >= kMaxNumPatchCables;
		return full ? Error::TOO_MANY_PATCH_CABLES : Error::INSUFFICIENT_RAM;
	}
	scalar = collection->getClipValueStorage(id);
	if (scalar == nullptr) {
		return Error::NONE;
	}
	changed = true;
	if (!existed) {
		createdResetEntry(action, collection, id);
	}
	int32_t old_value = existed ? stack->autoParam->getCurrentValue() : 0;
	bool automated = stack->autoParam->isAutomated();
	restoreClipValueToPreset(collection, stack, *scalar, id, automated);
	notifyResetValue(collection, stack, old_value, automated);
	return Error::NONE;
}
// Whether a reset deletes a route, one unautomated at a zero baseline, or recreates one missing with a nonzero
// baseline. Either rebuilds the clip's patching.
PLACE_SDRAM_TEXT bool resetChangesRoutes(PatchCableSet* cables, const PatchCablePresetValues& preset) {
	for (int32_t c = 0; std::cmp_less(c, cables->numPatchCables); ++c) {
		auto& cable = cables->patchCables[c];
		if (cable.clipValue.getPresetValue() == 0 && !cable.param.isAutomated()) {
			return true;
		}
	}
	return std::ranges::any_of(std::span(preset.entries).first(preset.count), [cables](const auto& entry) {
		return entry.value != 0 && cables->getParam(static_cast<int32_t>(entry.id)) == nullptr;
	});
}

template <typename Reset>
PLACE_SDRAM_TEXT Error resetPatchCableValues(PatchCableSet* cables, const PatchCablePresetValues& preset,
                                             const Reset& reset) {
	// Reset can delete zero-strength routes and reorder storage. Use stable
	// route IDs, including routes removed since the preset was loaded.
	std::array<int32_t, kMaxNumPatchCables * 2> ids_storage{};
	int32_t* ids = ids_storage.data();
	int32_t count = 0;
	for (int32_t c = 0; c < cables->numPatchCables; ++c) {
		auto& cable = cables->patchCables[c];
		ids[count++] = PatchCableSet::getParamId(cable.destinationParamDescriptor, cable.from);
	}
	for (int32_t c = 0; c < preset.count; ++c) {
		bool found = false;
		for (int32_t i = 0; i < count; ++i) {
			found |= static_cast<uint32_t>(ids[i]) == preset.entries[c].id;
		}
		if (!found && (preset.entries[c].value != 0)) {
			ids[count++] = static_cast<int32_t>(preset.entries[c].id);
		}
	}
	for (int32_t i = 0; i < count; ++i) {
		Error error = reset(ids[i], *preset.find(ids[i]) != 0);
		if (error != Error::NONE) {
			return error;
		}
	}
	return Error::NONE;
}
} // namespace

PLACE_SDRAM_TEXT Error ParamManager::resetValuesToPreset(ModelStackWithThreeMainThings* modelStack, Action& action,
                                                         bool apply, bool* changed) {
	bool changed_any = false;
	if (changed != nullptr) {
		*changed = false;
	}
	if (modelStack->modControllable == nullptr) {
		return Error::NONE;
	}
	using deluge::modulation::params::Kind;
	// Without the baselines, each would read as zero, so the reset would zero every value.
	if (!modelStack->modControllable->bindPresetValues(this)) {
		return Error::INSUFFICIENT_RAM;
	}
	// Baselines taken after a bind failed for memory, e.g. setting up a new song, may be values edited since, which
	// resetting to would keep the edits.
	if (modelStack->modControllable->presetValuesMayBeLate()) {
		return Error::INSUFFICIENT_RAM;
	}
	// Deleting or recreating a route rebuilds the clip's patching. Memory for that first, so a route the reset
	// deletes can't stay, playing nothing, in a slot. A reset which neither needs none.
	PatchingReservation reservation;
	for (auto* summary = summaries; apply && summary != paramCollectionsEnd(); ++summary) {
		if (summary->paramCollection->getParamKind() != Kind::PATCH_CABLE) {
			continue;
		}
		auto* cables = static_cast<PatchCableSet*>(summary->paramCollection);
		const auto& preset =
		    static_cast<ModControllableAudio*>(modelStack->modControllable)->getPresetPatchCableValues();
		if (resetChangesRoutes(cables, preset) && !reservation.add(cables)) {
			return Error::INSUFFICIENT_RAM;
		}
	}
	for (auto* summary = summaries; summary != paramCollectionsEnd(); ++summary) {
		auto* collection = summary->paramCollection;
		auto kind = collection->getParamKind();
		// Expression is not a preset parameter collection.
		if (kind != Kind::PATCHED && kind != Kind::UNPATCHED_SOUND && kind != Kind::UNPATCHED_GLOBAL
		    && kind != Kind::SEQUENCER && kind != Kind::MIDI && kind != Kind::PATCH_CABLE) {
			continue;
		}
		auto reset = [&](int32_t id, bool create) {
			Error error = resetParameterValue(collection, summary, modelStack, id, create, action, apply, changed_any);
			if (changed != nullptr) {
				*changed = changed_any;
			}
			return error;
		};
		Error error = Error::NONE;
		if (kind == Kind::PATCH_CABLE) {
			const auto& preset =
			    static_cast<ModControllableAudio*>(modelStack->modControllable)->getPresetPatchCableValues();
			error = resetPatchCableValues(static_cast<PatchCableSet*>(collection), preset, reset);
		}
		else if (kind == Kind::MIDI) {
			auto* instrument = static_cast<MIDIInstrument*>(modelStack->modControllable);
			for (int32_t cc = 0; cc < kNumCCNumbersIncludingFake && error == Error::NONE; ++cc) {
				error = reset(cc, instrument->getPresetMidiValue(cc) != 0);
			}
		}
		else {
			auto* set = static_cast<ParamSet*>(collection);
			for (int32_t id = 0; id < set->getNumParams() && error == Error::NONE; ++id) {
				error = reset(id, false);
			}
		}
		if (error != Error::NONE) {
			return error;
		}
	}
	return Error::NONE;
}

PLACE_SDRAM_TEXT Error ParamManager::resetValuesAsAction(ModelStackWithThreeMainThings* modelStack, Action& action,
                                                         bool& changed) {
	changed = false;
	// Record every value the reset changes before changing any, so a failure here changes nothing.
	Error error = resetValuesToPreset(modelStack, action, false);
	// Nothing differs from its baseline.
	if (error != Error::NONE || action.firstConsequence == nullptr) {
		return error;
	}
	// Failing to recreate a route or CC leaves the values reset so far undoable.
	error = resetValuesToPreset(modelStack, action, true, &changed);
	// A reset which failed before changing anything, e.g. without a slot for the only route it recreates, keeps the
	// redo history. Otherwise it replaces it.
	if (changed) {
		actionLogger.deleteLog(AFTER);
	}
	return error;
}
