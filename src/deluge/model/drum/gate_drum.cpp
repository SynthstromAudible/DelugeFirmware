/*
 * Copyright © 2015-2023 Synthstrom Audible Limited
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

#include "model/drum/gate_drum.h"
#include "board_config.h"
#include "definitions_cxx.hpp"
#include "model/drum/non_audio_drum.h"
#include "model/model_stack.h"
#include "modulation/arpeggiator.h"
#include "processing/engines/cv_engine.h"
#include "project/drum_type.h"
#include "project/lane_write_scope.h"
#include "storage/deserializer.h"
#include "storage/storage_manager.h"

import std.compat;
import deluge.base.text.number_format;

GateDrum::GateDrum() : NonAudioDrum(DrumType::GATE) {
	// The gate channel default (2) is applied by adoptDrum when it binds the DocDrum — the ctor runs before the drum is
	// bound, so it can't write the model here.
	arpSettings.numOctaves = deluge::project::kGateRowArpOctaves;
}

void GateDrum::noteOn(ModelStackWithThreeMainThings* modelStack, uint8_t velocity, int16_t const* mpeValues,
                      int32_t fromMIDIChannel, uint32_t sampleSyncLength, int32_t ticksLate, uint32_t samplesLate) {
	ArpeggiatorSettings* arpSettings = getArpSettings();
	ArpReturnInstruction instruction;
	// Run everything by the Arp...
	arpeggiator.noteOn(arpSettings, kNoteForDrum, velocity, &instruction, fromMIDIChannel, mpeValues);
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

void GateDrum::noteOff(ModelStackWithThreeMainThings* modelStack, int32_t velocity) {
	ArpeggiatorSettings* arpSettings = getArpSettings();
	ArpReturnInstruction instruction;
	// Run everything by the Arp...
	arpeggiator.noteOff(arpSettings, kNoteForDrum, &instruction);
	for (int32_t n = 0; n < ARP_MAX_INSTRUCTION_NOTES; n++) {
		if (instruction.glideNoteCodeOffPostArp[n] == ARP_NOTE_NONE) {
			break;
		}
		noteOffPostArp(instruction.glideNoteCodeOffPostArp[n], instruction.glideOutputMIDIChannelOff[n]);
	}
	for (int32_t n = 0; n < ARP_MAX_INSTRUCTION_NOTES; n++) {
		if (instruction.noteCodeOffPostArp[n] == ARP_NOTE_NONE) {
			break;
		}
		noteOffPostArp(instruction.noteCodeOffPostArp[n], instruction.outputMIDIChannelOff[n]);
	}
}

void GateDrum::killAllVoices() {
	if (hasActiveVoices()) {
		noteOff(nullptr);
	}
	arpeggiator.reset();
}

void GateDrum::writeToFile(Serializer& writer, bool savingSong, ParamManager* paramManager, Song* song) {
	writer.writeOpeningTagBeginning("gateOutput", true);
	writeDrumTagsToFile(writer, savingSong);
	writer.writeAttribute("channel", channel(), false);
	writer.writeOpeningTagEnd();

	NonAudioDrum::writeArpeggiatorToFile(writer);

	if (savingSong) {
		Drum::writeMIDICommandsToFile(writer, song);
	}
	writer.writeClosingTag("gateOutput", true, true);
}

Error GateDrum::readFromFile(Deserializer& reader, Song* song, Clip* clip, int32_t readAutomationUpToPos) {
	const deluge::project::LaneWriteScope load_scope{deluge::project::LaneWrite::Load}; // a read: no history holds it
	char const* tagName;

	while (*(tagName = reader.readNextTagOrAttributeName())) {
		if (NonAudioDrum::readDrumTagFromFile(reader, tagName)) {}
		else {
			reader.exitTag(tagName);
		}
	}

	return Error::NONE;
}

std::string GateDrum::getDrumName() {
	std::string buffer;
	if (!name().empty()) {
		buffer.append(name());
		buffer.append("\n");
	}
	buffer.append("GATE ");

	buffer.append(deluge::base::text::int_text(channel() + 1));

	return buffer;
}

int32_t GateDrum::getNumChannels() {
	return NUM_GATE_CHANNELS;
}

void GateDrum::noteOnPostArp(int32_t noteCodePostArp, ArpNote* arpNote, int32_t noteIndex) {
	NonAudioDrum::noteOnPostArp(noteCodePostArp, arpNote, noteIndex);
	const uint8_t gate = channel();
	arpNote->outputMemberChannel[noteIndex] = {.channel = gate}; // where the gate-off goes
	// Gate only - a gate drum doesn't drive a CV output
	cvEngine.sendNote(true, gate, ALL_NOTES_OFF);
}

void GateDrum::noteOffPostArp(int32_t noteCodePostArp, ArpNoteOutput sentOn) {
	NonAudioDrum::noteOffPostArp(noteCodePostArp, sentOn);
	cvEngine.sendNote(false, sentOn.sent() ? sentOn.channel : channel(), ALL_NOTES_OFF);
}
