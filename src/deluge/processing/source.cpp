/*
 * Copyright © 2014-2023 Synthstrom Audible Limited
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

#include "processing/source.h"
#include "definitions_cxx.hpp"
#include "dsp/dx/engine.h"
#include "gui/ui/browser/sample_browser.h"
#include "gui/ui/sound_editor.h"
#include "memory/memory_allocator_interface.h"
#include "model/sample/sample.h"
#include "model/settings/runtime_feature_settings.h"
#include "processing/engines/audio_engine.h"
#include "processing/sound/sound.h"
#include "processing/sound/synth_mode_traits.h"
#include "storage/audio/audio_file_manager.h"
#include "storage/cluster/cluster.h"
#include "storage/multi_range/multi_wave_table_range.h"
#include "storage/multi_range/multisample_range.h"
#include "storage/wave_table/wave_table.h"
#include "util/functions.h"
#include <algorithm>
#include <cstring>

Source::Source() {

	transpose = 0;
	cents = 0;
	repeatMode = SampleRepeatMode::CUT;

	// Synth stuff
	oscType = OscType::SQUARE;

	timeStretchAmount = 0;

	defaultRangeI = -1;
	dxPatch = nullptr;
}

Source::~Source() {
	// destruct dxPatch if it was allocated
	if (dxPatch != nullptr) {
		dxPatch->~DxPatch();
		delugeDealloc(dxPatch);
		dxPatch = nullptr;
	}
	destructAllMultiRanges();
}

// Destructs the actual MultiRanges, but doesn't actually deallocate the memory, aka calling empty() on the Array - the
// caller must do this.
void Source::destructAllMultiRanges() {
	for (int32_t e = 0; e < ranges.getNumElements(); e++) {
		AudioEngine::logAction("destructAllMultiRanges()");
		AudioEngine::routineWithClusterLoading();
		ranges.getElement(e)->~MultiRange();
	}
}

// Only to be called if already determined that oscType == OscType::SAMPLE
int32_t Source::getLengthInSamplesAtSystemSampleRate(int32_t note, bool forTimeStretching) {
	MultiRange* range = getRange(note);
	if (range == nullptr) {
		return 1; // Why did I put 1?
	}

	int32_t length =
	    ((SampleHolder*)range->getAudioFileHolder())->getLengthInSamplesAtSystemSampleRate(forTimeStretching);

	// A round-robin zone's alternates may be longer than the primary sample. Use the longest of all
	// of them, so a note auto-sized to sample length (e.g. when creating a note in the sequencer)
	// isn't cut short just because a shorter variant happens to be the primary.
	//
	// hasMultisampleRanges() rather than trusting the "only call this for SAMPLE" comment above:
	// both callers do check oscType today, but rrCount overlaps the wavetable holder, so a range
	// of the wrong type would give a garbage count and an `alternates` pointer to match.
	if (runtimeFeatureSettings.isOn(RuntimeFeatureSettingType::RoundRobinSampleVariants) && hasMultisampleRanges()) {
		auto* multisampleRange = static_cast<MultisampleRange*>(range);
		for (uint8_t slotIndex = 1; slotIndex <= multisampleRange->rrCount; slotIndex++) {
			SampleHolderForVoice* variantHolder = multisampleRange->getVariantHolder(slotIndex);
			if (variantHolder != nullptr && variantHolder->audioFile != nullptr) {
				length = std::max(length, variantHolder->getLengthInSamplesAtSystemSampleRate(forTimeStretching));
			}
		}
	}

	return length;
}

void Source::setCents(int32_t newCents) {
	cents = newCents;
	recalculateFineTuner();
}

void Source::recalculateFineTuner() {
	fineTuner.setup((int32_t)cents * 42949672);
}

// This function has to give the same result as Sound::renderingVoicesInStereo(). The duplication is for optimization.
bool Source::renderInStereo(Sound* s, SampleHolder* sampleHolder) {
	if (!AudioEngine::renderInStereo) {
		return false;
	}

	if (s->unisonStereoSpread && s->numUnison > 1) {
		return true;
	}

	return (oscType == OscType::SAMPLE && sampleHolder && sampleHolder->audioFile
	        && sampleHolder->audioFile->numChannels == 2)
	       || (oscType == OscType::INPUT_STEREO && (AudioEngine::micPluggedIn || AudioEngine::lineInPluggedIn));
}

void Source::detachAllAudioFiles() {
	for (int32_t e = 0; e < ranges.getNumElements(); e++) {
		if (!(e & 7)) { // 7 works, 15 occasionally drops voices - for multisampled synths
			AudioEngine::routineWithClusterLoading();
		}
		ranges.getElement(e)->detachAllAudioFiles();
	}
}

Error Source::loadAllSamples(bool mayActuallyReadFiles) {
	for (int32_t e = 0; e < ranges.getNumElements(); e++) {
		AudioEngine::logAction("Source::loadAllSamples");
		if (!(e & 3)) { // 3 works, 7 occasionally drops voices - for multisampled synths
			AudioEngine::routineWithClusterLoading();
		}
		if (mayActuallyReadFiles && shouldAbortLoading()) {
			return Error::ABORTED_BY_USER;
		}
		ranges.getElement(e)->loadAllAudioFiles(sampleControls.isCurrentlyReversed(), mayActuallyReadFiles);
	}

	return Error::NONE;
}

// Only to be called if already determined that oscType == OscType::SAMPLE
void Source::setReversed(bool newReversed) {
	sampleControls.reversed = newReversed;
	for (int32_t e = 0; e < ranges.getNumElements(); e++) {
		MultiRange* range = ranges.getElement(e);
		// Every loaded slot of the zone, not just slot 1: variants play reversed too. The variant table is
		// only read on a sample-shaped array; see getLengthInSamplesAtSystemSampleRate().
		uint8_t numSlots = hasMultisampleRanges() ? static_cast<MultisampleRange*>(range)->rrCount + 1 : 1;
		for (uint8_t slotIndex = 0; slotIndex < numSlots; slotIndex++) {
			SampleHolder* holder = (slotIndex == 0)
			                           ? static_cast<SampleHolder*>(range->getAudioFileHolder())
			                           : static_cast<MultisampleRange*>(range)->getVariantHolder(slotIndex);
			Sample* sample = (holder != nullptr) ? static_cast<Sample*>(holder->audioFile) : nullptr;
			if (sample == nullptr) {
				continue;
			}
			if (sampleControls.isCurrentlyReversed() && holder->endPos > sample->lengthInSamples) {
				holder->endPos = sample->lengthInSamples;
			}
			holder->claimClusterReasons(sampleControls.isCurrentlyReversed());
		}
	}
}

MultiRange* Source::getRange(int32_t note) {
	if (ranges.getNumElements() == 1) {
		return ranges.getElement(0);
	}
	else if (ranges.getNumElements() == 0) {
		return nullptr;
	}
	else {
		defaultRangeI = ranges.search(note, GREATER_OR_EQUAL);
		if (defaultRangeI == ranges.getNumElements()) {
			defaultRangeI--;
		}
		return ranges.getElement(defaultRangeI);
	}
}

int32_t Source::getRangeIndex(int32_t note) {
	if (ranges.getNumElements() <= 1) {
		return 0;
	}
	else {
		int32_t e = ranges.search(note, GREATER_OR_EQUAL);
		if (e == ranges.getNumElements()) {
			e--;
		}
		return e;
	}
}

MultiRange* Source::getOrCreateFirstRange() {
	if (!ranges.getNumElements()) {
		MultiRange* newRange = ranges.insertMultiRange(
		    0); // Default option - allowed e.g. for a new Sound where the current process is the Ranges get set up
		        // before oscType is switched over to SAMPLE - but this can't happen for WAVETABLE so that's ok
		if (!newRange) {
			return nullptr;
		}

		newRange->topNote = 32767;
		return newRange;
	}

	else {
		return ranges.getElement(0);
	}
}

bool Source::hasAtLeastOneAudioFileLoaded() {
	for (int32_t e = 0; e < ranges.getNumElements(); e++) {
		if (ranges.getElement(e)->getAudioFileHolder()->audioFile) {
			return true;
		}
	}
	return false;
}

void Source::doneReadingFromFile(Sound* sound) {

	SynthMode synthMode = sound->getSynthMode();

	if (!synth_mode::oscTypeApplies(synthMode)) {
		oscType = OscType::SINE;
	}
	else if (synth_mode::limitsToRingmoddableOscTypes(synthMode)) {
		oscType = std::min(oscType, kLastRingmoddableOscType);
	}

	bool isActualSampleOscillator = (synth_mode::mayHaveResourceOscillators(synthMode) && oscType == OscType::SAMPLE);

	if (oscType == OscType::SAMPLE) {
		for (int32_t e = 0; e < ranges.getNumElements(); e++) {
			MultisampleRange* range = (MultisampleRange*)ranges.getElement(e);
			if (isActualSampleOscillator) {
				range->sampleHolder.transpose += transpose;
				range->sampleHolder.setCents(range->sampleHolder.cents + cents);
			}
			else {
				range->sampleHolder.recalculateFineTuner();
			}
		}
	}

	if (isActualSampleOscillator) {
		transpose = 0;
		setCents(0);
	}

	else {
		recalculateFineTuner();
	}
}

// Only to be called if already determined that oscType == OscType::SAMPLE
bool Source::hasAnyLoopEndPoint() {
	for (int32_t e = 0; e < ranges.getNumElements(); e++) {
		MultisampleRange* range = (MultisampleRange*)ranges.getElement(e);
		if (range->sampleHolder.loopEndPos) {
			return true;
		}
		// A take's own sustain loop counts too: otherwise a sequenced note whose only loop-end marker is
		// on slot 2-4 never gets a note-off, and that take keeps looping. See
		// getLengthInSamplesAtSystemSampleRate() for the hasMultisampleRanges() check.
		if (runtimeFeatureSettings.isOn(RuntimeFeatureSettingType::RoundRobinSampleVariants)
		    && hasMultisampleRanges()) {
			for (uint8_t slotIndex = 1; slotIndex <= range->rrCount; slotIndex++) {
				SampleHolderForVoice* holder = range->getVariantHolder(slotIndex);
				if (holder != nullptr && holder->loopEndPos) {
					return true;
				}
			}
		}
	}
	return false;
}

// Return current osc type
OscType Source::getOscType() {
	return oscType;
}

// If setting to SAMPLE or WAVETABLE, you must call killAllVoices before this, because ranges is going to get
// emptied.
void Source::setOscType(OscType newType) {

	int32_t multiRangeSize;
	if (newType == OscType::SAMPLE) {
		multiRangeSize = sizeof(MultisampleRange);
possiblyDeleteRanges:
		if (ranges.elementSize != multiRangeSize) {

			/*
			if (ranges.anyRangeHasAudioFile()) {

			}

			destructAllMultiRanges();
			*/

doChangeType:
			Error error = ranges.changeType(multiRangeSize);
			if (error != Error::NONE) {
				destructAllMultiRanges();
				ranges.empty();
				soundEditor.currentMultiRangeIndex = 0;
				goto doChangeType; // Can't fail now it's empty.
			}

			oscType = newType;

			getOrCreateFirstRange(); // Ensure there's at least 1. If this returns NULL and we're in the SoundEditor or
			                         // something, we're screwed.

			if (soundEditor.currentMultiRangeIndex >= 0
			    && soundEditor.currentMultiRangeIndex < ranges.getNumElements()) {
				soundEditor.currentMultiRange =
				    (MultiRange*)ranges.getElementAddress(soundEditor.currentMultiRangeIndex);
			}
		}
	}
	else if (newType == OscType::WAVETABLE) {
		multiRangeSize = sizeof(MultiWaveTableRange);
		goto possiblyDeleteRanges;
	}

	oscType = newType;
	if (oscType == OscType::DX7) {
		ensureDxPatch();
	}
}

DxPatch* Source::ensureDxPatch() {
	if (dxPatch == nullptr) {
		DxEngine* engine = getDxEngine();
		if (engine == nullptr) {
			return nullptr;
		}
		dxPatch = engine->newPatch();
	}
	return dxPatch;
};

/*
    for (int32_t e = 0; e < ranges.getNumElements(); e++) {
        ranges.getElement(e)->
    }

 */
