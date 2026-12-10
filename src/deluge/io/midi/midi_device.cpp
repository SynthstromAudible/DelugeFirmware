/*
 * Copyright © 2021-2023 Synthstrom Audible Limited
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

#include "io/midi/midi_device.h"
#include "definitions_cxx.hpp"
#include "gui/l10n/l10n.h"
#include "io/debug/log.h"
#include "io/midi/midi_engine.h"
#include "model/model_stack.h"
#include "model/song/song.h"
#include "storage/storage_manager.h"
#include "util/sound_menu_open.h"
#include <string.h>

MIDICable::MIDICable() {
	connectionFlags = 0;
	sendClock = true;
	receiveClock = true;
	is_relative = false;
	midi_thru = midiEngine.midiThru;
	defaultVelocityToLevel = 0; // Means none set.
}

void MIDICable::writeReferenceToFile(Serializer& writer, char const* tagName) {
	writer.writeOpeningTagBeginning(tagName);
	writeReferenceAttributesToFile(writer);
	writer.closeTag();
}

bool MIDICable::wantsToOutputMIDIOnChannel(deluge::midi::Message message, int32_t filter) const {
	const deluge::midi::MpeZones& out = protocol.zones(deluge::midi::Direction::Out);
	auto lowerLastMember = out.lower_last_member();
	auto upperLastMember = out.upper_last_member();

	switch (filter) {
	case MIDI_CHANNEL_MPE_LOWER_ZONE:
		return lowerLastMember != 0;

	case MIDI_CHANNEL_MPE_UPPER_ZONE:
		return upperLastMember != 15;

	default:
		return (lowerLastMember == 0 || lowerLastMember < message.channel)
		       && (upperLastMember == 15 || upperLastMember > message.channel);
	}
}

void MIDICable::sendMessage(deluge::midi::Message message) {
	midiEngine.send(*this, message);
}

void MIDICable::sendSysex(const uint8_t* data, int32_t len) {
	midiEngine.send_sysex(*this, data, len);
}

size_t MIDICable::sendBufferSpace() const {
	return midiEngine.send_buffer_space(*this);
}

void MIDICable::sendRPN(int32_t channel, int32_t rpnMSB, int32_t rpnLSB, int32_t valueMSB) {
	for (const auto& message :
	     deluge::midi::rpn_messages(static_cast<uint8_t>(channel), static_cast<uint16_t>((rpnMSB << 7) | rpnLSB),
	                                static_cast<uint8_t>(valueMSB))) {
		sendMessage(message);
	}
}

void MIDICable::sendAllMCMs() {
	protocol.announce_output_zones([this](const deluge::midi::Message& message) { sendMessage(message); });
}

bool MIDICable::worthWritingToFile() {
	return (portWorthWriting(deluge::midi::Direction::In) || portWorthWriting(deluge::midi::Direction::Out)
	        || hasDefaultVelocityToLevelSet() || !sendClock || !receiveClock || is_relative || midi_thru);
}

void MIDICable::writePorts(Serializer& writer) {
	writePort(writer, deluge::midi::Direction::In, "input");
	writePort(writer, deluge::midi::Direction::Out, "output");
}

// Not to be called for MIDICableUSBHosted. readAHostedDeviceFromFile() handles that and needs to read the name and
// ids.
void MIDICable::readFromFile(Deserializer& reader) {
	char const* tagName;
	while (*(tagName = reader.readNextTagOrAttributeName())) {

		if (!strcmp(tagName, "input")) {
			readPort(reader, deluge::midi::Direction::In);
		}
		else if (!strcmp(tagName, "output")) {
			readPort(reader, deluge::midi::Direction::Out);
		}
		else if (!strcmp(tagName, "defaultVolumeVelocitySensitivity")) {
			defaultVelocityToLevel = reader.readTagOrAttributeValueInt();
		}
		else if (!strcmp(tagName, "sendClock")) {
			sendClock = reader.readTagOrAttributeValueInt();
		}

		else if (!strcmp(tagName, "receiveClock")) {
			receiveClock = reader.readTagOrAttributeValueInt();
		}

		else if (!strcmp(tagName, "is_relative")) {
			is_relative = reader.readTagOrAttributeValueInt();
		}

		else if (strcmp(tagName, "midi_thru") == 0) {
			midi_thru = reader.readTagOrAttributeValueInt() != 0;
		}

		reader.exitTag();
	}
}

// These only go into SETTINGS/MIDIDevices.XML
void MIDICable::writeDefinitionAttributesToFile(Serializer& writer) {
	if (hasDefaultVelocityToLevelSet()) {
		writer.writeAttribute("defaultVolumeVelocitySensitivity", defaultVelocityToLevel);
	}
	writer.writeAttribute("sendClock", sendClock);
	writer.writeAttribute("receiveClock", receiveClock);
	writer.writeAttribute("is_relative", is_relative);
	writer.writeAttribute("midi_thru", static_cast<int32_t>(midi_thru));
}

void MIDICable::writeToFile(Serializer& writer, char const* tagName) {
	writer.writeOpeningTagBeginning(tagName);
	writeReferenceAttributesToFile(writer);
	writeDefinitionAttributesToFile(writer);
	writer.writeOpeningTagEnd();
	writePorts(writer);
	writer.writeClosingTag(tagName);
}

void MIDICable::writePort(Serializer& writer, deluge::midi::Direction direction, char const* tagName) {

	const deluge::midi::MpeZones& zones = protocol.zones(direction);
	const uint8_t lowerLastMember = zones.lower_last_member();
	int32_t numUpperMemberChannels = 15 - zones.upper_last_member();

	if (numUpperMemberChannels || lowerLastMember) {
		writer.writeOpeningTag(tagName);

		if (lowerLastMember) {
			writer.writeOpeningTagBeginning("mpeLowerZone");
			writer.writeAttribute("numMemberChannels", lowerLastMember);
			writer.closeTag();
		}
		if (numUpperMemberChannels) {
			writer.writeOpeningTagBeginning("mpeUpperZone");
			writer.writeAttribute("numMemberChannels", numUpperMemberChannels);
			writer.closeTag();
		}

		writer.writeClosingTag(tagName);
	}
}

void MIDICable::readPort(Deserializer& reader, deluge::midi::Direction direction) {
	deluge::midi::ExpressionInput& expression = protocol.expression(direction);
	const auto lowerZoneLastMemberChannel = [&] { return expression.zones().lower_last_member(); };
	const auto upperZoneLastMemberChannel = [&] { return expression.zones().upper_last_member(); };
	MIDICable* deviceToSendMCMsOn = direction == deluge::midi::Direction::Out ? this : nullptr;
	char const* tagName;
	bool sentMPEConfig = false;
	while (*(tagName = reader.readNextTagOrAttributeName())) {
		if (!strcmp(tagName, "mpeLowerZone")) {

			char const* tagName;
			while (*(tagName = reader.readNextTagOrAttributeName())) {
				if (!strcmp(tagName, "numMemberChannels")) {

					if (!lowerZoneLastMemberChannel()) { // If value was already set, then leave it - the user or an
						                                 // MCM might have changed it since the file was last read.
						int32_t newMPELowerZoneLastMemberChannel = reader.readTagOrAttributeValueInt();
						if (newMPELowerZoneLastMemberChannel >= 0 && newMPELowerZoneLastMemberChannel < 16) {
							// Yields: moves itself out of the other zone's way, in case the user or an MCM has set
							// the other and that's the important one they want now.
							(void)expression.set_zone_yielding(deluge::midi::Zone::Lower,
							                                   static_cast<uint8_t>(newMPELowerZoneLastMemberChannel));
							if (deviceToSendMCMsOn) {
								deviceToSendMCMsOn->sendRPN(0, 0, 6, lowerZoneLastMemberChannel());
								sentMPEConfig = true;
							}
						}
					}
				}

				reader.exitTag();
			}
		}
		else if (!strcmp(tagName, "mpeUpperZone")) {

			char const* tagName;
			while (*(tagName = reader.readNextTagOrAttributeName())) {
				if (!strcmp(tagName, "numMemberChannels")) {
					// If value was already set, then leave it - the user or an MCM might have changed it since the file
					// was last read.
					if (upperZoneLastMemberChannel() == 15) {
						int32_t numUpperMemberChannels = reader.readTagOrAttributeValueInt();
						if (numUpperMemberChannels >= 0 && numUpperMemberChannels < 16) {
							// Yields: moves itself out of the other zone's way, in case the user or an MCM has set
							// the other and that's the important one they want now.
							(void)expression.set_zone_yielding(deluge::midi::Zone::Upper,
							                                   static_cast<uint8_t>(numUpperMemberChannels));
							if (deviceToSendMCMsOn) {
								deviceToSendMCMsOn->sendRPN(15, 0, 6, 15 - upperZoneLastMemberChannel());
								sentMPEConfig = true;
							}
						}
					}
				}

				reader.exitTag();
			}
		}

		reader.exitTag();
	}
}

bool MIDICable::portWorthWriting(deluge::midi::Direction direction) const {
	const deluge::midi::MpeZones& zones = protocol.zones(direction);
	return (zones.lower_last_member() || zones.upper_last_member() != 15);
}
