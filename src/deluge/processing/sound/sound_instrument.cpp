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

#include "processing/sound/sound_instrument.h"
#include "board_config.h" // PLACE_SDRAM_TEXT: thread-mode work
#include "definitions_cxx.hpp"
#include "dsp/core/stereo_sample.h"
#include "gui/views/view.h"
#include "model/clip/instrument_clip.h"
#include "model/model_stack.h"
#include "model/note/note_row.h"
#include "model/project_bridge/param_held.h"
#include "model/project_bridge/param_tree.h"
#include "model/song/song.h"
#include "model/voice/voice_part.h"
#include "modulation/arpeggiator.h"
#include "modulation/params/arp_param_set.h"
#include "modulation/params/param_manager.h"
#include "modulation/params/param_set.h"
#include "modulation/patch/patch_cable_set.h"
#include "playback/playback_handler.h"
#include "processing/engines/audio_engine.h"
#include "processing/players/player_block.h"
#include "project/doc_clip.h"
#include "storage/audio/audio_file_manager.h"
#include "storage/storage_manager.h"
#include "util/functions.h"
#include "util/misc.h"

namespace params = deluge::modulation::params;

SoundInstrument::SoundInstrument() : MelodicInstrument(OutputType::SYNTH) {
}

bool SoundInstrument::writeDataToFile(Serializer& writer, Clip* clipForSavingOutputOnly, Song* song) {

	// MelodicInstrument::writeDataToFile(writer, clipForSavingOutputOnly, song); // Nope, this gets called within the
	// below call
	writeMelodicInstrumentAttributesToFile(writer, clipForSavingOutputOnly, song);

	ParamManager* paramManager;

	// If saving Output only...
	if (clipForSavingOutputOnly) {
		paramManager = &clipForSavingOutputOnly->paramManager;

		// Or if saving Song...
	}
	else {

		// If no activeClip, that means no Clip has this Output, so there should be a backedUpParamManager that we
		// should use
		if (!activeClip) {
			paramManager = deluge::bridge::held_params(this, NULL);
		}
		else {
			paramManager = nullptr;
		}
	}

	auto* presetClip = static_cast<InstrumentClip*>(clipForSavingOutputOnly);
	const deluge::project::ArpRecord* presetArp =
	    presetClip != nullptr && presetClip->docClip_ != nullptr && presetClip->docClip_->values.arp
	        ? &*presetClip->docClip_->values.arp
	        : nullptr;
	// A preset saves its clip's arp; a song saves the track's own, which a new clip on it starts from, when its record
	// holds one (it was loaded with one).
	const deluge::project::ArpRecord* ownArp = docOutput_ != nullptr && docOutput_->arp ? &*docOutput_->arp : nullptr;
	ArpeggiatorSettings* arp = presetClip != nullptr ? &presetClip->arpSettings
	                           : ownArp != nullptr   ? &defaultArpSettings
	                                                 : nullptr;
	Sound::writeToFile(writer, presetClip == nullptr, paramManager, song, arp,
	                   presetClip != nullptr ? presetArp : ownArp, NULL);

	MelodicInstrument::writeMelodicInstrumentTagsToFile(writer, clipForSavingOutputOnly, song);

	return true;
}

// arpSettings optional - no need if you're loading a new V2.0 song where Instruments are all separate from Clips and
// won't store any arp stuff
Error SoundInstrument::readFromFile(Deserializer& reader, Song* song, Clip* clip, int32_t readAutomationUpToPos) {

	alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStackWithModControllable* modelStack =
	    setupModelStackWithSong(modelStackMemory, song)->addTimelineCounter(clip)->addModControllableButNoNoteRow(this);

	return Sound::readFromFile(reader, modelStack, readAutomationUpToPos, &defaultArpSettings);
}

void SoundInstrument::cutAllSound() {
	Sound::killAllVoices();
}

void SoundInstrument::renderOutput(ModelStack* modelStack, std::span<StereoSample> output,
                                   deluge::dsp::Q<31>* reverbBuffer, int32_t reverbAmountAdjust,
                                   int32_t sideChainHitPending, bool shouldLimitDelayFeedback, bool isClipActive) {
	// this should only happen in the rare case that this is called while replacing an instrument but after the clips
	// have been cleared
	if (!activeClip) [[unlikely]] {
		return;
	}
	ModelStackWithThreeMainThings* modelStackWithThreeMainThings =
	    modelStack->addTimelineCounter(activeClip)
	        ->addOtherTwoThingsButNoNoteRow(this, getParamManager(modelStack->song));

	if (skippingRendering) {
		core().compressor().dsp().reset();
		core().compressor().dsp().clear_gain_reduction();
	}
	else {
		Sound::render(modelStackWithThreeMainThings, output, reverbBuffer, sideChainHitPending, reverbAmountAdjust,
		              shouldLimitDelayFeedback, deluge::dsp::Q<24>::one(), recorder);
	}

	if (playbackHandler.isEitherClockActive() && !playbackHandler.ticksLeftInCountIn && isClipActive) {
		player().tick_samples(static_cast<int32_t>(output.size()));

		// No time to call the proper function and do error checking, sorry.
		ParamCollectionSummary* patchedParamsSummary = &modelStackWithThreeMainThings->paramManager->summaries[1];
		bool anyInterpolating = false;
		if constexpr (params::kNumParams > 64) {
			anyInterpolating = patchedParamsSummary->whichParamsAreInterpolating[0]
			                   || patchedParamsSummary->whichParamsAreInterpolating[1]
			                   || patchedParamsSummary->whichParamsAreInterpolating[2];
		}
		else {
			anyInterpolating = patchedParamsSummary->whichParamsAreInterpolating[0]
			                   || patchedParamsSummary->whichParamsAreInterpolating[1];
		}
		if (anyInterpolating) {
yesTickParamManagerForClip:
			modelStackWithThreeMainThings->paramManager->toForTimeline()->tickSamples(output.size(),
			                                                                          modelStackWithThreeMainThings);
		}
		else {

			// Try other options too.

			// No time to call the proper function and do error checking, sorry.
			ParamCollectionSummary* unpatchedParamsSummary = &modelStackWithThreeMainThings->paramManager->summaries[0];
			if constexpr (params::UNPATCHED_SOUND_MAX_NUM > 32) {
				if (unpatchedParamsSummary->whichParamsAreInterpolating[0]
				    || unpatchedParamsSummary->whichParamsAreInterpolating[1]) {
					goto yesTickParamManagerForClip;
				}
			}
			else {
				if (unpatchedParamsSummary->whichParamsAreInterpolating[0]) {
					goto yesTickParamManagerForClip;
				}
			}

			// No time to call the proper function and do error checking, sorry.
			ParamCollectionSummary* patchCablesSummary = &modelStackWithThreeMainThings->paramManager->summaries[2];
			if constexpr (kMaxNumPatchCables > 32) {
				if (patchCablesSummary->whichParamsAreInterpolating[0]
				    || patchCablesSummary->whichParamsAreInterpolating[1]) {
					goto yesTickParamManagerForClip;
				}
			}
			else {
				if (patchCablesSummary->whichParamsAreInterpolating[0]) {
					goto yesTickParamManagerForClip;
				}
			}

			// The arp's params interpolate as the unpatched ones do.
			if (ParamCollectionSummary* arpSummary =
			        modelStackWithThreeMainThings->paramManager->getArpParamSetSummary();
			    arpSummary != nullptr && arpSummary->whichParamsAreInterpolating[0]) {
				goto yesTickParamManagerForClip;
			}

			ParamCollectionSummary* expressionParamsSummary =
			    modelStackWithThreeMainThings->paramManager->getExpressionParamSetSummary();
			if constexpr (kNumExpressionDimensions > 32) {
				if (expressionParamsSummary->whichParamsAreInterpolating[0]
				    || expressionParamsSummary->whichParamsAreInterpolating[1]) {
					goto yesTickParamManagerForClip;
				}
			}
			else {
				if (expressionParamsSummary->whichParamsAreInterpolating[0]) {
					goto yesTickParamManagerForClip;
				}
			}
		}

		// Do the ParamManagers of each NoteRow, too
		for (int32_t i = 0; i < std::ssize(((InstrumentClip*)activeClip)->noteRows); i++) {
			NoteRow* thisNoteRow = &((InstrumentClip*)activeClip)->noteRows[i];
			// No time to call the proper function and do error checking, sorry.
			ParamCollectionSummary* expressionParamsSummary = &thisNoteRow->paramManager.summaries[0];
			bool result = false;
			if constexpr (kNumExpressionDimensions > 32) {
				result = expressionParamsSummary->whichParamsAreInterpolating[0]
				         || expressionParamsSummary->whichParamsAreInterpolating[1];
			}
			else {
				result = expressionParamsSummary->whichParamsAreInterpolating[0];
			}
			if (result) {
				modelStackWithThreeMainThings->setNoteRow(thisNoteRow, thisNoteRow->y());
				modelStackWithThreeMainThings->paramManager = &thisNoteRow->paramManager;
				thisNoteRow->paramManager.tickSamples(output.size(), modelStackWithThreeMainThings);
			}
		}
	}
}

deluge::storage::Walk SoundInstrument::walkSampleDemands(deluge::storage::SampleLoadVisitor& visitor) {
	// A synth read on its own also looks for its samples in its own folder. Within a song's load, in the song's.
	visitor.beginInstrumentScope(dirPath, name, ThingType::SYNTH, deluge::storage::ScopeRule::WhenReading);
	const deluge::storage::Walk walk = walkSourceDemands(visitor);
	visitor.endInstrumentScope();

	return walk;
}

void SoundInstrument::resyncLFOs(bool reset_state) {
	resyncGlobalLFOs(reset_state);
}

void SoundInstrument::setupPatching(ModelStackWithTimelineCounter* modelStack) {

	InstrumentClip* clip = (InstrumentClip*)modelStack->getTimelineCounterAllowNull();
	ParamManagerForTimeline* paramManager;
	if (clip) {
		paramManager = &clip->paramManager;

		ModelStackWithThreeMainThings* modelStackWithThreeMainThings =
		    modelStack->addOtherTwoThingsButNoNoteRow(this, paramManager);

		ensureInaccessibleParamPresetValuesWithoutKnobsAreZero(modelStackWithThreeMainThings);
	}
	else {
		paramManager = (ParamManagerForTimeline*)deluge::bridge::held_params(this, NULL);
		ensureInaccessibleParamPresetValuesWithoutKnobsAreZeroWithMinimalDetails(paramManager, modelStack->song);
	}

	ModelStackWithParamCollection* modelStackWithParamCollection =
	    paramManager->getPatchCableSet(modelStack->addOtherTwoThingsButNoNoteRow(this, paramManager));

	PatchCableSet* patchCableSet = (PatchCableSet*)modelStackWithParamCollection->paramCollection;

	patchCableSet->setupPatching(deluge::model::sound_of(modelStackWithParamCollection->owner),
	                             *modelStackWithParamCollection->paramManager);
}

bool SoundInstrument::setActiveClip(ModelStackWithTimelineCounter* modelStack, PgmChangeSend maySendMIDIPGMs) {

	bool clipChanged = MelodicInstrument::setActiveClip(modelStack, maySendMIDIPGMs);

	if (clipChanged && modelStack == nullptr) {
		bindPlayer(); // no clip: the player leaves the old clip's sets
	}
	if (clipChanged) {
		AudioEngine::mustUpdateReverbParamsBeforeNextRender = true;

		if (modelStack) {
			ParamManager* paramManager = &modelStack->getTimelineCounter()->paramManager;
			bindPlayer();

			// Grab mono expression params
			ExpressionParamSet* expressionParams = paramManager->getExpressionParamSet();
			if (expressionParams) {
				for (int32_t i = 0; i < kNumExpressionDimensions; i++) {
					monophonicExpressionValues[i] = expressionParams->params[i].getCurrentValue();
				}
			}
			else {
				for (int32_t i = 0; i < kNumExpressionDimensions; i++) {
					monophonicExpressionValues[i] = 0;
				}
			}
			expressionSourcesChangedAtSynthLevel.set();
		}
	}
	return clipChanged;
}

void SoundInstrument::setupWithoutActiveClip(ModelStack* modelStack) {

	ModelStackWithTimelineCounter* modelStackWithTimelineCounter = modelStack->addTimelineCounter(nullptr);

	setupPatching(modelStackWithTimelineCounter);

	ParamManager* paramManager = deluge::bridge::held_params(this, NULL);
	if (!paramManager) {
		FREEZE_WITH_ERROR("E173");
	}
	bindPlayer();

	// Clear mono expression params
	for (int32_t i = 0; i < kNumExpressionDimensions; i++) {
		monophonicExpressionValues[i] = 0;
	}
	expressionSourcesChangedAtSynthLevel.set();

	Instrument::setupWithoutActiveClip(modelStack);
}

ModelStackWithThreeMainThings* SoundInstrument::playerOwnerStack(void* memory, ParamManager* manager) {
	return setupModelStackWithSong(memory, currentSong)
	    ->addTimelineCounter(activeClip)
	    ->addOtherTwoThingsButNoNoteRow(deluge::model::owner_of(*static_cast<Output*>(this)), manager);
}

void SoundInstrument::bindPlayer() {
	auto* sets = activeClip != nullptr
	                 ? &activeClip->paramManager
	                 : static_cast<ParamManagerForTimeline*>(deluge::bridge::held_params(this, nullptr));
	deluge::players::bindTo(player(), sets, activeClip != nullptr, deluge::players::positionOf(activeClip, nullptr));
	if (player().bound()) {
		performInitialPatching(matrixBlock(player(), PresetGather::ALL));
	}
	AudioEngine::mustUpdateReverbParamsBeforeNextRender = true;
}

void SoundInstrument::prepareForHibernationOrDeletion() {
	Sound::prepareForHibernation();
}

void SoundInstrument::setupPatchingForAllParamManagers(Song* song) {
	song->setupPatchingForAllParamManagersForInstrument(this);
}

void SoundInstrument::deleteBackedUpParamManagers(Song* song) {
	deluge::bridge::drop_held_params(this);
	// Also retire this instrument's tree-resident automation stores (keyed by Output::id), so the persistent tree
	// stays a faithful mirror of live owners. Safe here: deleteForModControllable above destroyed every parked
	// ParamManager, and the instrument's clips are gone by the time an Output is deleted, so nothing is still bound
	// to these stores. No-op when the instrument was never saved (no id).
	if (std::optional<uint32_t> ownId = id()) {
		deluge::bridge::release_owner_lanes(*song, deluge::project::OwnerId::instrument(*ownId));
	}
}

extern bool expressionValueChangesMustBeDoneSmoothly;

void SoundInstrument::monophonicExpressionEvent(int32_t newValue, int32_t expressionDimension) {
	expressionSourcesChangedAtSynthLevel[expressionDimension] = true;
	monophonicExpressionValues[expressionDimension] = newValue;
}

// Unlike NonAudioInstrument's, this goes straight to the voices playing the note, then updates the Arp's MPE values
// (an arpeggiated or monophonic note-on may need them) and sends the change on the sound's MIDI out.
void SoundInstrument::polyphonicExpressionEventOnChannelOrNote(int32_t newValue, int32_t expressionDimension,
                                                               int32_t channelOrNoteNumber,
                                                               MIDICharacteristic whichCharacteristic) {
	AudioExcludedSection section; // the voices' and the arpeggiator's values change together
	int32_t s = expressionDimension + util::to_underlying(PatchSource::X);
	editableVoicePool().for_each([&](SoundVoice& voice) {
		if (voice.kernel.input_characteristic(whichCharacteristic) == channelOrNoteNumber) {
			if (expressionValueChangesMustBeDoneSmoothly) {
				voice.kernel.expression_event_smooth(newValue, s);
			}
			else {
				voiceExpressionImmediate(voice, newValue, s);
			}
		}
	});

	// Must update MPE values in Arp too - useful either if it's on, or if we're in true monophonic mode - in either
	// case, we could need to suddenly do a note-on for a different note that the Arp knows about, and need these MPE
	// values.
	int32_t n, nEnd;
	if (whichCharacteristic == MIDICharacteristic::NOTE) {
		n = searchArpNotes(arpeggiator.notes, channelOrNoteNumber);
		if (n < static_cast<int32_t>(arpeggiator.notes.size())) {
			nEnd = 0;
			goto lookAtArpNote;
		}
		return;
	}
	nEnd = static_cast<int32_t>(arpeggiator.notes.size());
	for (n = 0; n < nEnd; n++) {
lookAtArpNote:
		ArpNote* arpNote = &arpeggiator.notes[n];
		if (arpNote->inputCharacteristics[util::to_underlying(whichCharacteristic)] == channelOrNoteNumber) {
			arpNote->mpeValues[expressionDimension] = newValue >> 16;
		}
	}

	sendPolyphonicExpressionToMidiOut(newValue, expressionDimension, channelOrNoteNumber, whichCharacteristic);
}

void SoundInstrument::sendNote(ModelStackWithThreeMainThings* modelStack, bool isOn, int32_t noteCode,
                               int16_t const* mpeValues, int32_t fromMIDIChannel, uint8_t velocity,
                               uint32_t sampleSyncLength, int32_t ticksLate, uint32_t samplesLate) {

	if (!inValidState) {
		return;
	}

	if (isOn) {
		noteOn(modelStack, &arpeggiator, noteCode, mpeValues, sampleSyncLength, ticksLate, samplesLate, velocity,
		       fromMIDIChannel);
	}
	else {
		noteOff(modelStack, &arpeggiator, noteCode);
	}
}

ArpeggiatorSettings* SoundInstrument::getArpSettings(InstrumentClip* clip) {
	return MelodicInstrument::getArpSettings(clip);
}

bool SoundInstrument::readTagFromFile(Deserializer& reader, char const* tagName) {
	return MelodicInstrument::readTagFromFile(reader, tagName);
}

deluge::storage::Walk SoundInstrument::walkCrucialSampleDemands(deluge::storage::SampleLoadVisitor& visitor) {
	return walkSampleDemands(visitor);
}

// Any time it gets edited, we want to grab the default arp settings from the activeClip
void SoundInstrument::beenEdited(bool shouldMoveToEmptySlot) {
	if (activeClip) {
		defaultArpSettings.cloneFrom(&((InstrumentClip*)activeClip)->arpSettings);
	}
	Instrument::beenEdited(shouldMoveToEmptySlot);
}

// Returns num ticks til next arp event
int32_t SoundInstrument::doTickForwardForArp(ModelStack* modelStack, int32_t currentPos) {
	if (!activeClip) {
		return 2147483647;
	}

	ModelStackWithThreeMainThings* modelStackWithThreeMainThings =
	    modelStack->addTimelineCounter(activeClip)
	        ->addOtherTwoThingsButNoNoteRow(this, getParamManager(modelStack->song));

	ArpeggiatorSettings* arpSettings = getArpSettings();
	const deluge::players::ManagerReads managerReads{*modelStackWithThreeMainThings->paramManager};
	arpSettings->values = reads(managerReads).arp_values();

	ArpReturnInstruction instruction;

	int32_t ticksTilNextArpEvent =
	    arpeggiator.doTickForward(arpSettings, &instruction, currentPos, activeClip->currentlyPlayingReversed);

	ModelStackWithSoundFlags* modelStackWithSoundFlags = modelStackWithThreeMainThings->addSoundFlags();

	bool atLeastOneOff = false;
	for (int32_t n = 0; n < ARP_MAX_INSTRUCTION_NOTES; n++) {
		if (instruction.glideNoteCodeOffPostArp[n] == ARP_NOTE_NONE) {
			break;
		}
		atLeastOneOff = true;
		noteOffPostArpeggiator(modelStackWithSoundFlags, instruction.glideNoteCodeOffPostArp[n]);
	}
	for (int32_t n = 0; n < ARP_MAX_INSTRUCTION_NOTES; n++) {
		if (instruction.noteCodeOffPostArp[n] == ARP_NOTE_NONE) {
			break;
		}
		atLeastOneOff = true;
		noteOffPostArpeggiator(modelStackWithSoundFlags, instruction.noteCodeOffPostArp[n]);
	}
	if (atLeastOneOff) {
		invertReversed = false;
	}
	process_postarp_notes(modelStackWithSoundFlags, arpSettings, instruction);

	return ticksTilNextArpEvent;
}

deluge::model::ReverbCandidate SoundInstrument::reverbCandidate(deluge::model::ReverbCandidate best) {
	return activeClip ? Sound::reverbCandidate(best, activeClip->paramManager) : best;
}

ArpeggiatorBase* SoundInstrument::getArp() {
	return &arpeggiator;
}

bool SoundInstrument::noteIsOn(int32_t noteCode, bool resetTimeEntered) {
	AudioExcludedSection section; // walks this Sound's voices, which the render edits (free on the audio tier)

	ArpeggiatorSettings* arpSettings = getArpSettings();

	if (arpSettings != nullptr
	    && (arpSettings->mode != ArpMode::OFF || config().voicing.polyphony == PolyphonyMode::LEGATO
	        || config().voicing.polyphony == PolyphonyMode::MONO)) {
		int32_t n = searchArpNotes(arpeggiator.notes, noteCode);
		if (n >= static_cast<int32_t>(arpeggiator.notes.size())) {
			return false;
		}
		ArpNote* arpNote = &arpeggiator.notes[n];
		return (arpNote->inputCharacteristics[util::to_underlying(MIDICharacteristic::NOTE)] == noteCode);
	}

	// The first voice sounding the note, not releasing (is ignoring releasing notes right?); its envelope's entry time
	// is reset under the same exclusion it was found in.
	return voicePool().read([&](const SoundVoiceHost::List& voices) {
		for (SoundVoice* voice : voices) {
			if (voice->kernel.note_code() == noteCode && voice->kernel.envelope(0).stage() < Envelope::Stage::RELEASE) {
				if (resetTimeEntered) {
					voice->kernel.reset_envelope0_time_entered(AudioEngine::voiceClock());
				}
				return true;
			}
		}
		return false;
	});
}
