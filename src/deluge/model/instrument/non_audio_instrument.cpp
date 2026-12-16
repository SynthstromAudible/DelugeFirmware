/*
 * Copyright © 2017-2023 Synthstrom Audible Limited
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

#include "model/instrument/non_audio_instrument.h"
#include "arp/params.h"
#include "arp/values.h"
#include "definitions_cxx.hpp"
#include "dsp/core/fixed_point.h"
#include "dsp/core/stereo_sample.h"
#include "model/clip/instrument_clip.h"
#include "model/instrument/melodic_instrument.h"
#include "model/model_stack.h"
#include "modulation/arpeggiator.h"
#include "modulation/params/arp_param_set.h"
#include "modulation/params/param.h"
#include "processing/engines/cv_engine.h"
#include "project/doc_output.h" // complete DocOutput type for seedDocOutputIdentity + setters
#include "storage/deserializer.h"
#include "storage/storage_manager.h"
#include "util/functions.h"
#include "util/misc.h"
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>

// Called (via virtual dispatch) from adoptOutput's load-bridge seed and the clone/replace blocks in
// song.cpp/view.cpp.
void NonAudioInstrument::seedDocOutputIdentity() {
	MelodicInstrument::seedDocOutputIdentity();
	if (doc() != nullptr) {
		writeDoc()->device.write().channel = getChannel();
	}
}

void NonAudioInstrument::projectRecord(Song& song) {
	MelodicInstrument::projectRecord(song);
	if (doc() != nullptr) {
		channel = doc()->device->channel;
	}
}

// Every write funnels through this setter (native cache + record; guarded, no FREEZE), like
// Output::set*()/Instrument::set*().
void NonAudioInstrument::setChannel(int newChannel) {
	channel = newChannel;
	if (doc() != nullptr) {
		writeDoc()->device.write().channel = getChannel();
	}
}

void NonAudioInstrument::renderOutput(ModelStack* modelStack, std::span<StereoSample> output,
                                      deluge::dsp::Q<31>* reverbBuffer, int32_t reverbAmountAdjust,
                                      int32_t sideChainHitPending, bool shouldLimitDelayFeedback, bool isClipActive) {
	// MIDI / CV arpeggiator
	if (activeClip) {
		InstrumentClip* activeInstrumentClip = (InstrumentClip*)activeClip;
		// The clip's arp plays its own set's values: its instrument's clip player's, where it plays them
		if (const std::optional<deluge::arp::Values> played = clip_player().arp_values()) {
			arpeggiator.play_by(*played);
		}

		if (activeInstrumentClip->arpSettings.mode != ArpMode::OFF) {
			uint32_t gateThreshold = arpeggiator.values().unsigned_word(deluge::arp::param::kGate);
			// The arp's stored rate word is the knob, Q31.
			uint32_t phaseIncrement =
			    activeInstrumentClip->arpSettings.getPhaseIncrement(ArpeggiatorSettings::rate_from_knob(
			        deluge::dsp::Q<31>::from_raw(arpeggiator.values()[deluge::arp::param::kRate])));

			ArpReturnInstruction instruction;

			arpeggiator.render(&activeInstrumentClip->arpSettings, &instruction, output.size(), gateThreshold,
			                   phaseIncrement);

			for (int32_t n = 0; n < ARP_MAX_INSTRUCTION_NOTES; n++) {
				if (instruction.glideNoteCodeOffPostArp[n] == ARP_NOTE_NONE) {
					break;
				}
				noteOffPostArp(instruction.glideNoteCodeOffPostArp[n], instruction.glideOutputMIDIChannelOff[n],
				               kDefaultLiftValue, n); // Is there some better option than using the default lift
				                                      // value? The lift event wouldn't have occurred yet...
			}
			for (int32_t n = 0; n < ARP_MAX_INSTRUCTION_NOTES; n++) {
				if (instruction.noteCodeOffPostArp[n] == ARP_NOTE_NONE) {
					break;
				}
				noteOffPostArp(instruction.noteCodeOffPostArp[n], instruction.outputMIDIChannelOff[n],
				               kDefaultLiftValue, n); // Is there some better option than using the default lift
				                                      // value? The lift event wouldn't have occurred yet...
			}
			if (instruction.arpNoteOn != nullptr) {
				for (int32_t n = 0; n < ARP_MAX_INSTRUCTION_NOTES; n++) {
					if (instruction.arpNoteOn->noteCodeOnPostArp[n] == ARP_NOTE_NONE) {
						break;
					}
					noteOnPostArp(instruction.arpNoteOn->noteCodeOnPostArp[n], instruction.arpNoteOn, n);
					instruction.arpNoteOn->noteStatus[n] = ArpNoteStatus::PLAYING;
				}
			}
		}
	}
}

void NonAudioInstrument::sendNote(ModelStackWithThreeMainThings* modelStack, bool isOn, int32_t noteCodePreArp,
                                  int16_t const* mpeValues, int32_t fromMIDIChannel, uint8_t velocity,
                                  uint32_t sampleSyncLength, int32_t ticksLate, uint32_t samplesLate) {

	ArpeggiatorSettings* arpSettings = nullptr;
	if (activeClip) {
		arpSettings = &((InstrumentClip*)activeClip)->arpSettings;
	}

	ArpReturnInstruction instruction;

	// Note on
	if (isOn) {

		// Run everything by the Arp...
		arpeggiator.noteOn(arpSettings, noteCodePreArp, velocity, &instruction, fromMIDIChannel, mpeValues);

		// If the note was already sounding, the Arp switches it off first so note-ons and note-offs stay paired
		for (int32_t n = 0; n < ARP_MAX_INSTRUCTION_NOTES; n++) {
			if (instruction.noteCodeOffPostArp[n] == ARP_NOTE_NONE) {
				break;
			}
			noteOffPostArp(instruction.noteCodeOffPostArp[n], instruction.outputMIDIChannelOff[n], kDefaultLiftValue,
			               n);
		}

		if (instruction.arpNoteOn != nullptr) {
			for (int32_t n = 0; n < ARP_MAX_INSTRUCTION_NOTES; n++) {
				if (instruction.arpNoteOn->noteCodeOnPostArp[n] == ARP_NOTE_NONE) {
					break;
				}
				noteOnPostArp(instruction.arpNoteOn->noteCodeOnPostArp[n], instruction.arpNoteOn, n);
				instruction.arpNoteOn->noteStatus[n] = ArpNoteStatus::PLAYING;
			}
		}
	}

	// Note off
	else {

		// Run everything by the Arp...
		arpeggiator.noteOff(arpSettings, noteCodePreArp, &instruction);

		for (int32_t n = 0; n < ARP_MAX_INSTRUCTION_NOTES; n++) {
			if (instruction.glideNoteCodeOffPostArp[n] == ARP_NOTE_NONE) {
				break;
			}
			noteOffPostArp(instruction.glideNoteCodeOffPostArp[n], instruction.glideOutputMIDIChannelOff[n], velocity,
			               n);
		}
		for (int32_t n = 0; n < ARP_MAX_INSTRUCTION_NOTES; n++) {
			if (instruction.noteCodeOffPostArp[n] == ARP_NOTE_NONE) {
				break;
			}
			noteOffPostArp(instruction.noteCodeOffPostArp[n], instruction.outputMIDIChannelOff[n], velocity, n);
		}
		// CV instruments could switch on a note to do a glide
		if (type == OutputType::CV) {
			if (instruction.arpNoteOn != nullptr) {
				for (int32_t n = 0; n < ARP_MAX_INSTRUCTION_NOTES; n++) {
					if (instruction.arpNoteOn->noteCodeOnPostArp[n] == ARP_NOTE_NONE) {
						break;
					}
					noteOnPostArp(instruction.arpNoteOn->noteCodeOnPostArp[n], instruction.arpNoteOn, n);
				}
			}
		}
	}
}

void NonAudioInstrument::polyphonicExpressionEventOnChannelOrNote(int32_t newValue, int32_t expressionDimension,
                                                                  int32_t channelOrNoteNumber,
                                                                  MIDICharacteristic whichCharacteristic) {
	int32_t n;
	int32_t nEnd;

	// If for note, we can search right to it.
	if (whichCharacteristic == MIDICharacteristic::Note) {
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

			// Update the MPE value in the ArpNote. If arpeggiating, it'll get read from there the next time there's a
			// note-on-post-arp. I realise this is potentially frequent writing when it's only going to be read
			// occasionally, but since we're already this far (the Instrument being notified), it's hardly any extra
			// work.
			arpNote->mpeValues[expressionDimension] = newValue >> 16;

			// Send this even if arp is on and this note isn't currently sounding: its release might still be
			for (int32_t i = 0; i < ARP_MAX_INSTRUCTION_NOTES; i++) {
				if (arpNote->noteCodeOnPostArp[i] == ARP_NOTE_NONE
				    || arpNote->outputMemberChannel[i] == MIDI_CHANNEL_NONE) {
					break;
				}
				polyphonicExpressionEventPostArpeggiator(newValue, arpNote->noteCodeOnPostArp[i], expressionDimension,
				                                         arpNote, i);
			}
		}
	}
}

// Returns num ticks til next arp event
int32_t NonAudioInstrument::doTickForwardForArp(ModelStack* modelStack, int32_t currentPos) {
	if (!activeClip) {
		return 2147483647;
	}

	ArpReturnInstruction instruction;

	int32_t ticksTilNextArpEvent = arpeggiator.doTickForward(&((InstrumentClip*)activeClip)->arpSettings, &instruction,
	                                                         currentPos, activeClip->currentlyPlayingReversed);

	for (int32_t n = 0; n < ARP_MAX_INSTRUCTION_NOTES; n++) {
		if (instruction.glideNoteCodeOffPostArp[n] == ARP_NOTE_NONE) {
			break;
		}
		noteOffPostArp(instruction.glideNoteCodeOffPostArp[n], instruction.glideOutputMIDIChannelOff[n],
		               kDefaultLiftValue,
		               n); // Is there some better option than using the default lift value? The lift
		                   // event wouldn't have occurred yet...
	}
	for (int32_t n = 0; n < ARP_MAX_INSTRUCTION_NOTES; n++) {
		if (instruction.noteCodeOffPostArp[n] == ARP_NOTE_NONE) {
			break;
		}
		noteOffPostArp(instruction.noteCodeOffPostArp[n], instruction.outputMIDIChannelOff[n], kDefaultLiftValue,
		               n); // Is there some better option than using the default lift value? The lift
		                   // event wouldn't have occurred yet...
	}
	if (instruction.arpNoteOn != nullptr) {
		for (int32_t n = 0; n < ARP_MAX_INSTRUCTION_NOTES; n++) {
			if (instruction.arpNoteOn->noteCodeOnPostArp[n] == ARP_NOTE_NONE) {
				break;
			}
			noteOnPostArp(instruction.arpNoteOn->noteCodeOnPostArp[n], instruction.arpNoteOn, n);
			// Otherwise it stays PENDING and the next render or tick sends its note-on again
			instruction.arpNoteOn->noteStatus[n] = ArpNoteStatus::PLAYING;
		}
	}

	return ticksTilNextArpEvent;
}

// Unlike other Outputs, these don't have ParamManagers backed up at the Song level
ParamManager* NonAudioInstrument::getParamManager(Song* song) {

	if (activeClip) {
		return &activeClip->paramManager;
	}
	else {
		return nullptr;
	}
}

bool NonAudioInstrument::readTagFromFile(Deserializer& reader, char const* tagName) {

	char const* slotXMLTag = getSlotXMLTag();

	if (!strcmp(tagName, slotXMLTag)) {
		setChannel(reader.readTagOrAttributeValueInt());
	}

	else {
		return MelodicInstrument::readTagFromFile(reader, tagName);
	}

	reader.exitTag();
	return true;
}

bool NonAudioInstrument::needsEarlyPlayback() const {
	return (type == OutputType::MIDI_OUT && channel == MIDI_CHANNEL_TRANSPOSE);
}
