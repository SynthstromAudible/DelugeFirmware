/*
 * Copyright © 2026 Sean Ditny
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

// A sound's or effect's MIDI-learned knobs: learning them, and handling the CCs and pitch bend they are learned to.
// Apart from the audio processing in mod_controllable_audio.cpp, so that the host tests build and run it.
#include "definitions_cxx.hpp"
#include "gui/ui/ui.h"
#include "gui/views/automation_view.h"
#include "gui/views/instrument_clip_view.h"
#include "gui/views/performance_view.h"
#include "gui/views/view.h"
#include "hid/display/display.h"
#include "io/midi/midi_device.h"
#include "io/midi/midi_engine.h"
#include "io/midi/midi_takeover.h"
#include "model/clip/instrument_clip.h"
#include "model/mod_controllable/mod_controllable_audio.h"
#include "model/model_stack.h"
#include "model/note/note_row.h"
#include "model/output.h"
#include "model/song/song.h"
#include "modulation/knob.h"
#include "modulation/params/param_collection.h"
#include "modulation/params/param_manager.h"
#include "modulation/params/param_set.h"
#include <algorithm>

namespace params = deluge::modulation::params;

// A knob is learned to an unpatched parameter, or on a sound to a patched parameter or a patch cable's strength.
ModelStackWithAutoParam* ModControllableAudio::getParamFromMIDIKnob(MIDIKnob& knob,
                                                                    ModelStackWithThreeMainThings* modelStack) {
	ParamCollectionSummary* summary;
	int32_t param_id;

	if (knob.paramDescriptor.isJustAParam()) {
		int32_t p = knob.paramDescriptor.getJustTheParam();

		// Sequencer parameter, which only instrument clips and kit rows have
		if (p >= params::SEQUENCER_START) {
			summary = modelStack->paramManager->getSequencerParamSetSummary();
			if (summary == nullptr) {
				return nullptr;
			}
			ModelStackWithParamId* modelStackWithParamId =
			    modelStack->addParamCollectionAndId(summary->paramCollection, summary, p - params::SEQUENCER_START);
			return summary->paramCollection->getAutoParamFromId(modelStackWithParamId);
		}

		// Unpatched parameter
		if (p >= params::UNPATCHED_START) {
			summary = modelStack->paramManager->getUnpatchedParamSetSummary();
			ModelStackWithParamId* modelStackWithParamId =
			    modelStack->addParamCollectionAndId(summary->paramCollection, summary, p - params::UNPATCHED_START);
			return summary->paramCollection->getAutoParamFromId(modelStackWithParamId);
		}

		// Actual (patched) parameter
		summary = modelStack->paramManager->getPatchedParamSetSummary();
		param_id = p;
	}

	// Patch cable strength
	else {
		summary = modelStack->paramManager->getPatchCableSetSummary();
		param_id = knob.paramDescriptor.data;
	}

	ModelStackWithParamId* modelStackWithParamId =
	    modelStack->addParamCollectionAndId(summary->paramCollection, summary, param_id);

	// A route the clip lacks isn't created by looking it up: the edit which writes it creates it
	// (ParamCollection::setValueFromControl()), so a CC short of MIDI takeover's pickup value creates nothing.
	return summary->paramCollection->getAutoParamFromId(modelStackWithParamId);
}

ModelStackWithThreeMainThings* ModControllableAudio::addNoteRowIndexAndStuff(ModelStackWithTimelineCounter* modelStack,
                                                                             int32_t noteRowIndex) {
	NoteRow* noteRow = nullptr;
	int32_t noteRowId = 0;
	ParamManager* paramManager;

	if (noteRowIndex != -1) {
		InstrumentClip* clip = (InstrumentClip*)modelStack->getTimelineCounter();
		if (noteRowIndex >= clip->noteRows.getNumElements()) {
			FREEZE_WITH_ERROR("E406");
			// If resumed, fall back to the Clip-level paramManager rather than reading past the end of noteRows
			return modelStack->addNoteRow(0, nullptr)->addOtherTwoThings(this, &clip->paramManager);
		}
		noteRow = clip->noteRows.getElement(noteRowIndex);
		noteRowId = clip->getNoteRowId(noteRow, noteRowIndex);
		paramManager = &noteRow->paramManager;
	}
	else {
		if (modelStack->timelineCounterIsSet()) {
			paramManager = &modelStack->getTimelineCounter()->paramManager;
		}
		else {
			paramManager = modelStack->song->getBackedUpParamManagerPreferablyWithClip(
			    this,
			    nullptr); // Could be NULL if a NonAudioInstrument - those don't back up any paramManagers (when they
			              // even have them).
		}
	}

	ModelStackWithThreeMainThings* modelStackWithThreeMainThings =
	    modelStack->addNoteRow(noteRowId, noteRow)->addOtherTwoThings(this, paramManager);
	return modelStackWithThreeMainThings;
}

bool ModControllableAudio::offerReceivedCCToLearnedParamsForClip(MIDICable& cable, uint8_t channel, uint8_t ccNumber,
                                                                 uint8_t value,
                                                                 ModelStackWithTimelineCounter* modelStack,
                                                                 int32_t noteRowIndex) {
	bool messageUsed = false;

	// For each MIDI knob...
	for (MIDIKnob& knob : midi_knobs) {

		// If this is the knob...
		if (knob.midiInput.equalsNoteOrCC(&cable, channel, ccNumber)) {

			messageUsed = true;
			// While a song is written the edit waits for it (Output::SongWrite).
			if (Output::SongWrite::waitForParameterInput(modelStack->getTimelineCounterAllowNull())) {
				return true;
			}

			// See if this message is evidence that the knob is not "relative"
			if (value >= 16 && value < 112) {
				knob.relative = false;
			}

			int32_t modPos = 0;
			int32_t modLength = 0;
			uint32_t modRowLength = 0;
			bool isStepEditing = false;

			if (modelStack->timelineCounterIsSet()) {
				TimelineCounter* timelineCounter = modelStack->getTimelineCounter();

				// Only if this exact TimelineCounter is having automation step-edited, we can set the value for just a
				// region.
				if (view.modLength
				    && timelineCounter == view.activeModControllableModelStack.getTimelineCounterAllowNull()) {
					modPos = view.modPos;
					modLength = view.modLength;
					modRowLength = view.modRowLength;
					isStepEditing = true;
				}

				timelineCounter->possiblyCloneForArrangementRecording(modelStack);
			}

			// Ok, that above might have just changed modelStack->timelineCounter. So we're basically starting from
			// scratch now from that.
			ModelStackWithThreeMainThings* modelStackWithThreeMainThings =
			    addNoteRowIndexAndStuff(modelStack, noteRowIndex);

			ModelStackWithAutoParam* modelStackWithParam = getParamFromMIDIKnob(knob, modelStackWithThreeMainThings);

			// A route this clip lacks is created by the edit which writes it, or with Track Link by the shared
			// baseline's.
			if (modelStackWithParam != nullptr && modelStackWithParam->paramCollection != nullptr) {
				int32_t newKnobPos;
				int32_t currentValue;

				// Holding note pads in the clip view locks a local param on those notes instead of step-automating it
				HeldNoteLock held = isStepEditing
				                        ? instrumentClipView.noteLocks.getHeldValue(modelStackWithParam, &currentValue)
				                        : HeldNoteLock::NONE;
				if (held == HeldNoteLock::NO_NOTE) {
					continue; // No held note plays this param's Sound
				}
				bool noteLock = (held == HeldNoteLock::LOCK);

				// get current value
				if (noteLock) {}
				else if (isStepEditing) {
					currentValue = modelStackWithParam->paramCollection->getValueToShow(modelStackWithParam, modPos);
				}
				else {
					currentValue = modelStackWithParam->paramCollection->getValueForControl(modelStackWithParam);
				}

				// convert current value to knobPos to compare to cc value being received
				int32_t knobPos =
				    modelStackWithParam->paramCollection->paramValueToKnobPos(currentValue, modelStackWithParam);

				// calculate new knob position based on value received and deluge current value
				newKnobPos =
				    MidiTakeover::calculateKnobPos(cable, knobPos, value, &knob, false, CC_NUMBER_NONE, isStepEditing);

				// is the cc being received for the same value as the current knob pos? If so, do nothing, unless the
				// controller is at a linked route's shared value: that recalls the route in clips lacking it.
				if (newKnobPos == knobPos) {
					if (!noteLock && !isStepEditing && newKnobPos == MidiTakeover::knobPosFromCC(value)) {
						Error error = Output::recallLinkedRoute(modelStackWithParam);
						if (error != Error::NONE) {
							display->displayError(error);
						}
					}
					continue;
				}

				// Convert the New Knob Position to a Parameter Value
				int32_t newValue =
				    modelStackWithParam->paramCollection->knobPosToParamValue(newKnobPos, modelStackWithParam);

				// Set the new Parameter Value for the MIDI Learned Parameter
				if (noteLock) {
					instrumentClipView.noteLocks.setHeldValue(modelStackWithParam, newValue);
				}
				else if (modLength != 0) {
					modelStackWithParam->paramCollection->setStepFromControl(
					    newValue, modelStackWithParam, static_cast<uint32_t>(modPos), static_cast<uint32_t>(modLength),
					    modRowLength);
				}
				else {
					modelStackWithParam->paramCollection->setValueFromControl(newValue, modelStackWithParam);
				}

				// if you're in automation view and editing the same parameter that was just updated
				// by a learned midi knob, then re-render the pads on the automation editor grid
				if (getRootUI() == &automationView && !automationView.onArrangerView) {
					Clip* clip = (Clip*)modelStack->getTimelineCounter();
					// check that the clip that the param is being edited for is the same as the
					// current clip as the current clip is what's actively displayed in automation view
					if (clip == getCurrentClip()) {
						// pass the current clip because you want to check that you're editing the param
						// for the same clip active in automation view
						int32_t id = modelStackWithParam->paramId;
						params::Kind kind = modelStackWithParam->paramCollection->getParamKind();
						automationView.possiblyRefreshAutomationEditorGrid(clip, kind, id);
					}
				}
			}
		}
	}
	return messageUsed;
}

bool ModControllableAudio::offerReceivedCCToLearnedParamsForSong(
    MIDICable& cable, uint8_t channel, uint8_t ccNumber, uint8_t value,
    ModelStackWithThreeMainThings* modelStackWithThreeMainThings) {
	bool messageUsed = false;

	// For each MIDI knob...
	for (MIDIKnob& knob : midi_knobs) {

		// If this is the knob...
		if (knob.midiInput.equalsNoteOrCC(&cable, channel, ccNumber)) {

			messageUsed = true;
			// While a song is written the edit waits for it (Output::SongWrite).
			if (Output::SongWrite::waitForParameterInput(
			        modelStackWithThreeMainThings->getTimelineCounterAllowNull())) {
				return true;
			}

			// See if this message is evidence that the knob is not "relative"
			if (value >= 16 && value < 112) {
				knob.relative = false;
			}

			int32_t modPos = 0;
			int32_t modLength = 0;
			uint32_t modRowLength = 0;
			bool isStepEditing = false;

			if (modelStackWithThreeMainThings->timelineCounterIsSet()) {
				TimelineCounter* timelineCounter = modelStackWithThreeMainThings->getTimelineCounter();

				// Only if this exact TimelineCounter is having automation step-edited, we can set the value for just a
				// region.
				if (view.modLength
				    && timelineCounter == view.activeModControllableModelStack.getTimelineCounterAllowNull()) {
					modPos = view.modPos;
					modLength = view.modLength;
					modRowLength = view.modRowLength;
					isStepEditing = true;
				}
			}

			ModelStackWithAutoParam* modelStackWithParam = getParamFromMIDIKnob(knob, modelStackWithThreeMainThings);

			if (modelStackWithParam && modelStackWithParam->autoParam) {
				int32_t newKnobPos;
				int32_t currentValue;

				// Holding note pads in the clip view locks a local param on those notes instead of step-automating it
				HeldNoteLock held = isStepEditing
				                        ? instrumentClipView.noteLocks.getHeldValue(modelStackWithParam, &currentValue)
				                        : HeldNoteLock::NONE;
				if (held == HeldNoteLock::NO_NOTE) {
					continue; // No held note plays this param's Sound
				}
				bool noteLock = (held == HeldNoteLock::LOCK);

				// get current value
				if (noteLock) {}
				else if (isStepEditing) {
					currentValue = modelStackWithParam->autoParam->getValuePossiblyAtPos(modPos, modelStackWithParam);
				}
				else {
					currentValue = modelStackWithParam->paramCollection->getValueForControl(modelStackWithParam);
				}

				// convert current value to knobPos to compare to cc value being received
				int32_t knobPos =
				    modelStackWithParam->paramCollection->paramValueToKnobPos(currentValue, modelStackWithParam);

				// calculate new knob position based on value received and deluge current value
				newKnobPos =
				    MidiTakeover::calculateKnobPos(cable, knobPos, value, &knob, false, CC_NUMBER_NONE, isStepEditing);

				// is the cc being received for the same value as the current knob pos? If so, do nothing
				if (newKnobPos == knobPos) {
					continue;
				}

				// Convert the New Knob Position to a Parameter Value
				int32_t newValue =
				    modelStackWithParam->paramCollection->knobPosToParamValue(newKnobPos, modelStackWithParam);

				// Set the new Parameter Value for the MIDI Learned Parameter
				if (noteLock) {
					instrumentClipView.noteLocks.setHeldValue(modelStackWithParam, newValue);
				}
				else if (modLength != 0) {
					modelStackWithParam->paramCollection->setStepFromControl(
					    newValue, modelStackWithParam, static_cast<uint32_t>(modPos), static_cast<uint32_t>(modLength),
					    modRowLength);
				}
				else {
					modelStackWithParam->paramCollection->setValueFromControl(newValue, modelStackWithParam);
				}

				// check if you're currently editing the same learned param in automation view or
				// performance view if so, you will need to refresh the automation editor grid or the
				// performance view
				RootUI* rootUI = getRootUI();
				if (rootUI == &automationView || rootUI == &performanceView) {
					int32_t id = modelStackWithParam->paramId;
					params::Kind kind = modelStackWithParam->paramCollection->getParamKind();

					if (rootUI == &automationView) {
						automationView.possiblyRefreshAutomationEditorGrid(nullptr, kind, id);
					}
					else {
						performanceView.possiblyRefreshPerformanceViewDisplay(kind, id, newKnobPos);
					}
				}
			}
		}
	}
	return messageUsed;
}

// Returns true if the message was used by something
bool ModControllableAudio::offerReceivedPitchBendToLearnedParams(MIDICable& cable, uint8_t channel, uint8_t data1,
                                                                 uint8_t data2,
                                                                 ModelStackWithTimelineCounter* modelStack,
                                                                 int32_t noteRowIndex) {

	bool messageUsed = false;

	// For each MIDI knob...
	for (MIDIKnob& knob : midi_knobs) {

		// If this is the knob...
		if (knob.midiInput.equalsNoteOrCC(&cable, channel,
		                                  128)) { // I've got 128 representing pitch bend here... why again?

			messageUsed = true;
			// While a song is written the edit waits for it (Output::SongWrite).
			if (Output::SongWrite::waitForParameterInput(modelStack->getTimelineCounterAllowNull())) {
				return true;
			}

			// Only if this exact TimelineCounter is having automation step-edited, we can set the value for just a
			// region.
			int32_t modPos = 0;
			int32_t modLength = 0;
			uint32_t modRowLength = 0;

			if (modelStack->timelineCounterIsSet()) {
				TimelineCounter* timelineCounter = modelStack->getTimelineCounter();
				if (view.modLength
				    && timelineCounter == view.activeModControllableModelStack.getTimelineCounterAllowNull()) {
					modPos = view.modPos;
					modLength = view.modLength;
					modRowLength = view.modRowLength;
				}

				timelineCounter->possiblyCloneForArrangementRecording(modelStack);
			}

			// Ok, that above might have just changed modelStack->timelineCounter. So we're basically starting from
			// scratch now from that.
			ModelStackWithThreeMainThings* modelStackWithThreeMainThings =
			    addNoteRowIndexAndStuff(modelStack, noteRowIndex);

			ModelStackWithAutoParam* modelStackWithParam = getParamFromMIDIKnob(knob, modelStackWithThreeMainThings);

			// A route this clip lacks is created by the edit which writes it, or with Track Link by the shared
			// baseline's.
			if (modelStackWithParam->paramCollection != nullptr) {

				uint32_t value14 = (uint32_t)data1 | ((uint32_t)data2 << 7);

				int32_t newValue = (value14 << 18) - 2147483648;

				// Holding note pads in the clip view locks a local param on those notes instead of step-automating it
				int32_t heldValue;
				HeldNoteLock held = modLength
				                        ? instrumentClipView.noteLocks.getHeldValue(modelStackWithParam, &heldValue)
				                        : HeldNoteLock::NONE;
				if (held == HeldNoteLock::LOCK) {
					instrumentClipView.noteLocks.setHeldValue(modelStackWithParam, newValue);
				}
				else if (held == HeldNoteLock::NONE && modLength != 0) {
					modelStackWithParam->paramCollection->setStepFromControl(
					    newValue, modelStackWithParam, static_cast<uint32_t>(modPos), static_cast<uint32_t>(modLength),
					    modRowLength);
				}
				else if (held == HeldNoteLock::NONE) {
					modelStackWithParam->paramCollection->setValueFromControl(newValue, modelStackWithParam);
				}
				return true;
			}
		}
	}
	return messageUsed;
}

// whichKnob is either which physical mod knob, or which MIDI CC code.
// For mod knobs, supply midiChannel as 255
// Returns false if fail due to insufficient RAM.
bool ModControllableAudio::learnKnob(MIDICable* cable, ParamDescriptor paramDescriptor, uint8_t whichKnob,
                                     uint8_t modKnobMode, uint8_t midiChannel, Song* song) {
	// If a mod knob
	if (midiChannel >= 16) {
		return false;
	}

	// Was there a MIDI knob already set to control this thing?
	auto result = std::ranges::find_if(midi_knobs, [&](const MIDIKnob& knob) -> bool {
		return knob.midiInput.equalsNoteOrCC(cable, midiChannel, whichKnob) && paramDescriptor == knob.paramDescriptor;
	});

	try {
		MIDIKnob& knob = result != midi_knobs.end()
		                     ? *result                    // If it already exists, use that one
		                     : midi_knobs.emplace_back(); // If it doesn't exist, create a new one
		knob.midiInput.noteOrCC = whichKnob;
		knob.midiInput.channelOrZone = midiChannel;
		knob.midiInput.cable = cable;
		knob.paramDescriptor = paramDescriptor;
		knob.relative = (whichKnob != 128); // Guess that it's relative, unless this is a pitch-bend "knob"
		return true;

	} catch (...) {
		return false;
	}
}

// Returns whether anything was found to unlearn
bool ModControllableAudio::unlearnKnobs(ParamDescriptor paramDescriptor, Song* song) {
	// I've deactivated the unlearning of mod knobs, mainly because, if you want to unlearn a MIDI knob, you might not
	// want to also deactivate a mod knob to the same param at the same time
	size_t erased = std::erase_if(midi_knobs, [&](const MIDIKnob& knob) -> bool {
		return knob.paramDescriptor == paramDescriptor; //<
	});

	if (erased > 0) {
		ensureInaccessibleParamPresetValuesWithoutKnobsAreZero(song);
	}

	return erased > 0;
}
