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

// MIDI CCs and pitch bend as the MIDI engine hands them over, offered to the parameters they're learned to, and
// held while a song is written (Output::SongWrite). Apart from the rest of the playback handler, so that the host
// tests build and run it.
#include "definitions_cxx.hpp"
#include "gui/ui/sound_editor.h"
#include "gui/ui/ui.h"
#include "gui/views/view.h"
#include "io/midi/midi_device.h"
#include "io/midi/midi_follow.h"
#include "model/mod_controllable/mod_controllable_audio.h"
#include "model/model_stack.h"
#include "model/output.h"
#include "model/song/song.h"
#include "playback/playback_handler.h"

ModelStackWithThreeMainThings* Song::setupModelStackWithSongAsTimelineCounter(void* memory) {
	return setupModelStackWithThreeMainThingsButNoNoteRow(memory, this, &globalEffectable, this, &paramManager);
}

void PlaybackHandler::midiCCReceived(MIDICable& cable, uint8_t channel, uint8_t ccNumber, uint8_t value,
                                     bool* doingMidiThru) {
	// true only if it's an MPE member channel, and therefore only used for per note expression
	bool isMPE = cable.ports[MIDI_DIRECTION_INPUT_TO_DELUGE].isChannelPartOfAnMPEZone(channel);

	if (isMPE) {
		cable.inputChannels[channel].defaultInputMPEValues[1] = (value - 64) << 9;
	}
	else {
		int32_t channelOrZone = cable.ports[MIDI_DIRECTION_INPUT_TO_DELUGE].channelToZone(channel);
		// If the SoundEditor is the active UI, give it first dibs on the message
		if (getCurrentUI() == &soundEditor && soundEditor.midiCCReceived(cable, channelOrZone, ccNumber, value)) {
			return;
		}
		// then midi learn is second priority
		else if (currentUIMode == UI_MODE_MIDI_LEARN) {
			view.ccReceivedForMIDILearn(cable, channelOrZone, ccNumber, value);
			// we don't want this learn to immediately trigger the thing it was learnt to so just return
			return;
		}
		// check if it was learned to on/off commands (loop, drums, section launch etc.)
		else if (offerNoteToLearnedThings(cable, value > 0, channelOrZone + IS_A_CC, ccNumber)) {
			return;
		}
	}

	char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStack* modelStack = setupModelStackWithSong(modelStackMemory, currentSong);

	handleParameterCC(cable, channel, ccNumber, value, doingMidiThru, modelStack, isMPE);
}

// While a song is written, a parameter's edit waits for it (Output::SongWrite).
void PlaybackHandler::handleParameterCC(MIDICable& cable, uint8_t channel, uint8_t ccNumber, uint8_t value,
                                        bool* doingMidiThru, ModelStack* modelStack, bool isMPE) {
	Output::SongWrite::beginInput();
	offerReceivedCCToParams(cable, channel, ccNumber, value, doingMidiThru, modelStack, isMPE);
	Output::SongWrite::endInput(
	    {.cable = &cable, .kind = Output::SongWrite::Input::CC, .channel = channel, .data1 = ccNumber, .data2 = value});
}

// The parameter handlers, and while not replaying input which waited for a song's write, the instruments too.
void PlaybackHandler::offerReceivedCCToParams(MIDICable& cable, uint8_t channel, uint8_t ccNumber, uint8_t value,
                                              bool* doingMidiThru, ModelStack* modelStack, bool isMPE) {
	char modelStackMemory[MODEL_STACK_MAX_SIZE];

	// See if midi cc received should be processed by midi follow mode
	midiFollow.midiCCReceived(cable, channel, ccNumber, value, doingMidiThru, modelStack);

	// See if midi cc received has been learned to a song param
	ModelStackWithThreeMainThings* modelStackWithThreeMainThings =
	    currentSong->setupModelStackWithSongAsTimelineCounter(modelStackMemory);
	if (modelStackWithThreeMainThings) {
		ModControllableAudio* modControllable = (ModControllableAudio*)modelStackWithThreeMainThings->modControllable;
		if (modControllable) {
			modControllable->offerReceivedCCToLearnedParamsForSong(cable, channel, ccNumber, value,
			                                                       modelStackWithThreeMainThings);
		}
	}

	// Go through all Outputs...
	for (Output* thisOutput = currentSong->firstOutput; thisOutput; thisOutput = thisOutput->next) {

		// If it has an activeClip... (Hmm, interesting, we don't allow MIDI control of params when no activeClip?
		// Yeah this checks out, as the various offerReceivedCCToLearnedParams()'s require a timelineCounter, but
		// this seems restrictive for the user...)
		if (thisOutput->getActiveClip()) {

			ModelStackWithTimelineCounter* modelStackWithTimelineCounter =
			    modelStack->addTimelineCounter(thisOutput->getActiveClip());

			if (!isMPE) {
				// See if it's learned to a parameter
				// NOTE: this call may change modelStackWithTimelineCounter->timelineCounter etc!
				thisOutput->offerReceivedCCToLearnedParams(cable, channel, ccNumber, value,
				                                           modelStackWithTimelineCounter);
			}

			if (!Output::SongWrite::replaying()) {
				thisOutput->offerReceivedCC(modelStackWithTimelineCounter, cable, channel, ccNumber, value,
				                            doingMidiThru);
			}
		}
	}
}

bool dealingWithReceivedMIDIPitchBendRightNow = false;

void PlaybackHandler::pitchBendReceived(MIDICable& cable, uint8_t channel, uint8_t data1, uint8_t data2,
                                        bool* doingMidiThru) {

	bool isMPE = cable.ports[MIDI_DIRECTION_INPUT_TO_DELUGE].isChannelPartOfAnMPEZone(channel);

	if (isMPE) {
		cable.inputChannels[channel].defaultInputMPEValues[0] = (((uint32_t)data1 | ((uint32_t)data2 << 7)) - 8192)
		                                                        << 2;
	}
	else {
		// If the SoundEditor is the active UI, give it first dibs on the message
		if (getCurrentUI() == &soundEditor) {
			if (soundEditor.pitchBendReceived(cable, channel, data1, data2)) {
				return;
			}
		}
	}

	char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStack* modelStack = setupModelStackWithSong(modelStackMemory, currentSong);

	dealingWithReceivedMIDIPitchBendRightNow = true;
	// While a song is written, a learned parameter's edit waits for it (Output::SongWrite).
	Output::SongWrite::beginInput();

	// See if pitch bend received should be processed by midi follow mod
	midiFollow.pitchBendReceived(cable, channel, data1, data2, doingMidiThru, modelStack);

	// Go through all Outputs...
	for (Output* thisOutput = currentSong->firstOutput; thisOutput; thisOutput = thisOutput->next) {

		ModelStackWithTimelineCounter* modelStackWithTimelineCounter =
		    modelStack->addTimelineCounter(thisOutput->getActiveClip());

		bool usedForParam = false;

		if (!isMPE && modelStackWithTimelineCounter->timelineCounterIsSet()) { // Do we still need to check this?
			// See if it's learned to a parameter
			usedForParam = thisOutput->offerReceivedPitchBendToLearnedParams(
			    cable, channel, data1, data2,
			    modelStackWithTimelineCounter); // NOTE: this call may change
			                                    // modelStackWithTimelineCounter->timelineCounter etc!
		}

		if (!usedForParam) {
			thisOutput->offerReceivedPitchBend(modelStackWithTimelineCounter, cable, channel, data1, data2,
			                                   doingMidiThru);
		}
	}

	Output::SongWrite::endInput({.cable = &cable,
	                             .kind = Output::SongWrite::Input::PITCH_BEND,
	                             .channel = channel,
	                             .data1 = data1,
	                             .data2 = data2});
	dealingWithReceivedMIDIPitchBendRightNow = false;
}

// Input which waited for a song's write, handled as it would have been as it arrived, but for what was handled then:
// live expression, MIDI thru, the sound editor's, MIDI learn's and learned commands' use of it.
void replayParameterInput(const Output::SongWrite::WaitingInput& input) {
	if (currentSong == nullptr) {
		return;
	}
	MIDICable& cable = *input.cable;
	char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStack* modelStack = setupModelStackWithSong(modelStackMemory, currentSong);
	bool thru = false;
	if (input.kind == Output::SongWrite::Input::CC) {
		bool isMPE = cable.ports[MIDI_DIRECTION_INPUT_TO_DELUGE].isChannelPartOfAnMPEZone(input.channel);
		playbackHandler.offerReceivedCCToParams(cable, input.channel, input.data1, input.data2, &thru, modelStack,
		                                        isMPE);
		return;
	}
	// A pitch bend's parameter use is only through learned knobs, not MIDI Follow, and never on an MPE member channel.
	for (Output* output = currentSong->firstOutput; output != nullptr; output = output->next) {
		ModelStackWithTimelineCounter* stack = modelStack->addTimelineCounter(output->getActiveClip());
		if (stack->timelineCounterIsSet()) {
			output->offerReceivedPitchBendToLearnedParams(cable, input.channel, input.data1, input.data2, stack);
		}
	}
}
