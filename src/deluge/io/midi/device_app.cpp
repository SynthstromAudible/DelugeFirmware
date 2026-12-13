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

#include "io/midi/device_app.h"
#include "gui/l10n/l10n.h"
#include "io/midi/midi_device.h"
#include "io/midi/midi_device_manager.h"
#include "io/midi/midi_engine.h"
#include "storage/storage_manager.h"
#include <cstring>
#include <optional>

using deluge::midi::Device;
using deluge::midi::DeviceKind;
using deluge::midi::Direction;
using deluge::midi::UpstreamPort;

char const* displayName(const Device& device) {
	switch (device.kind()) {
	case DeviceKind::Din:
		return deluge::l10n::get(deluge::l10n::String::STRING_FOR_DIN_PORTS);
	case DeviceKind::UsbUpstream:
		switch (device.upstream_port()) {
		case UpstreamPort::Midi:
			return deluge::l10n::get(deluge::l10n::String::STRING_FOR_UPSTREAM_USB_PORT_1);
		case UpstreamPort::Mpe:
			return deluge::l10n::get(deluge::l10n::String::STRING_FOR_UPSTREAM_USB_PORT_2);
		case UpstreamPort::Sysex:
			return deluge::l10n::get(deluge::l10n::String::STRING_FOR_UPSTREAM_USB_PORT_3_SYSEX);
		}
		return "";
	case DeviceKind::UsbDownstream:
		return device.name().c_str();
	}
	return "";
}

namespace {
/// How a file names the computer's port @p port.
char const* upstreamPortName(UpstreamPort port) {
	switch (port) {
	case UpstreamPort::Midi:
		return "upstreamUSB";
	case UpstreamPort::Mpe:
		return "upstreamUSB2";
	case UpstreamPort::Sysex:
		return "upstreamUSB3";
	}
	return "upstreamUSB";
}
} // namespace

void writeDeviceToFlash(const Device& device, uint8_t* memory) {
	switch (device.kind()) {
	case DeviceKind::Din:
		*(uint16_t*)memory = VENDOR_ID_DIN;
		break;
	case DeviceKind::UsbUpstream:
		switch (device.upstream_port()) {
		case UpstreamPort::Midi:
			*(uint16_t*)memory = VENDOR_ID_UPSTREAM_USB;
			break;
		case UpstreamPort::Mpe:
			*(uint16_t*)memory = VENDOR_ID_UPSTREAM_USB2;
			break;
		case UpstreamPort::Sysex:
			*(uint16_t*)memory = VENDOR_ID_UPSTREAM_USB3;
			break;
		}
		break;
	case DeviceKind::UsbDownstream:
		*(uint16_t*)memory = device.vendor_id();
		*(uint16_t*)(memory + 2) = device.product_id();
		break;
	}
}

void writeReferenceAttributes(const Device& device, Serializer& writer, bool any_port) {
	switch (device.kind()) {
	case DeviceKind::Din:
		// Same line. Usually the user wouldn't have default velocity sensitivity set
		writer.writeAttribute("port", "din", false);
		break;
	case DeviceKind::UsbUpstream:
		// Same line. Usually the user wouldn't have default velocity sensitivity set for their computer.
		writer.writeAttribute("port", upstreamPortName(device.upstream_port()), false);
		break;
	case DeviceKind::UsbDownstream:
		// The device's name, not its port's: a reference names the device, then (hostPort) its port
		writer.writeAttribute("name",
		                      device.endpoint() != nullptr ? device.endpoint()->name().c_str() : device.name().c_str());
		writer.writeAttributeHex("vendorId", device.vendor_id(), 4);
		writer.writeAttributeHex("productId", device.product_id(), 4);
		// A port of a several-port device is named, from 1; a reference meaning any port names none
		if (const std::optional<uint8_t> port = MIDIDeviceManager::savedHostPort(device, any_port)) {
			writer.writeAttribute("hostPort", *port);
		}
		break;
	}
}

void writeReferenceToFile(const Device& device, Serializer& writer, char const* tagName, bool any_port) {
	writer.writeOpeningTagBeginning(tagName);
	writeReferenceAttributes(device, writer, any_port);
	writer.closeTag();
}

namespace {
/// The settings only `MIDIDevices.XML` keeps.
void writeDefinitionAttributes(const Device& device, Serializer& writer) {
	const deluge::midi::DeviceSettings& settings = device.settings();
	if (settings.velocity_to_level != 0) {
		writer.writeAttribute("defaultVolumeVelocitySensitivity", settings.velocity_to_level);
	}
	writer.writeAttribute("sendClock", settings.send_clock);
	writer.writeAttribute("receiveClock", settings.receive_clock);
	writer.writeAttribute("is_relative", settings.relative);
	writer.writeAttribute("midi_thru", static_cast<int32_t>(settings.thru));
}
} // namespace

void writeDeviceToFile(const Device& device, Serializer& writer, char const* tagName) {
	writer.writeOpeningTagBeginning(tagName);
	writeReferenceAttributes(device, writer);
	writeDefinitionAttributes(device, writer);
	writer.writeOpeningTagEnd();
	writePorts(device, writer);
	writer.writeClosingTag(tagName);
}

bool readDeviceTag(Device& device, char const* tagName, Deserializer& reader) {
	deluge::midi::DeviceSettings& settings = device.settings();
	if (!strcmp(tagName, "input")) {
		readPort(device, reader, Direction::In);
	}
	else if (!strcmp(tagName, "output")) {
		readPort(device, reader, Direction::Out);
	}
	else if (!strcmp(tagName, "defaultVolumeVelocitySensitivity")) {
		settings.velocity_to_level = reader.readTagOrAttributeValueInt();
	}
	else if (!strcmp(tagName, "sendClock")) {
		settings.send_clock = reader.readTagOrAttributeValueInt();
	}
	else if (!strcmp(tagName, "receiveClock")) {
		settings.receive_clock = reader.readTagOrAttributeValueInt();
	}
	else if (!strcmp(tagName, "is_relative")) {
		settings.relative = reader.readTagOrAttributeValueInt();
	}
	else if (!strcmp(tagName, "midi_thru")) {
		settings.thru = reader.readTagOrAttributeValueInt() != 0;
	}
	else {
		return false;
	}
	return true;
}

void readDeviceFromFile(Device& device, Deserializer& reader) {
	char const* tagName;
	while (*(tagName = reader.readNextTagOrAttributeName())) {
		(void)readDeviceTag(device, tagName, reader);
		reader.exitTag();
	}
}

bool deviceWorthWriting(const Device& device) {
	const deluge::midi::DeviceSettings& settings = device.settings();
	return portWorthWriting(device, Direction::In) || portWorthWriting(device, Direction::Out)
	       || settings.velocity_to_level != 0 || !settings.send_clock || !settings.receive_clock || settings.relative
	       || settings.thru;
}

void writePorts(const Device& device, Serializer& writer) {
	writePort(device, writer, Direction::In, "input");
	writePort(device, writer, Direction::Out, "output");
}

void writePort(const Device& device, Serializer& writer, Direction direction, char const* tagName) {
	const deluge::midi::MpeZones& zones = device.group().zones(direction);
	const uint8_t lowerLastMember = zones.lower_last_member();
	const int32_t numUpperMemberChannels = 15 - zones.upper_last_member();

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

void readPort(Device& device, Deserializer& reader, Direction direction) {
	deluge::midi::ExpressionInput& expression = device.group().expression(direction);
	const auto lowerZoneLastMemberChannel = [&] { return expression.zones().lower_last_member(); };
	const auto upperZoneLastMemberChannel = [&] { return expression.zones().upper_last_member(); };
	const bool announce = direction == Direction::Out;
	char const* tagName;
	while (*(tagName = reader.readNextTagOrAttributeName())) {
		if (!strcmp(tagName, "mpeLowerZone")) {
			char const* tagName;
			while (*(tagName = reader.readNextTagOrAttributeName())) {
				if (!strcmp(tagName, "numMemberChannels")) {
					// If value was already set, then leave it - the user or an MCM might have changed it since the file
					// was last read.
					if (!lowerZoneLastMemberChannel()) {
						int32_t newMPELowerZoneLastMemberChannel = reader.readTagOrAttributeValueInt();
						if (newMPELowerZoneLastMemberChannel >= 0 && newMPELowerZoneLastMemberChannel < 16) {
							// Yields: moves itself out of the other zone's way, in case the user or an MCM has set
							// the other and that's the important one they want now.
							(void)expression.set_zone_yielding(deluge::midi::Zone::Lower,
							                                   static_cast<uint8_t>(newMPELowerZoneLastMemberChannel));
							if (announce) {
								midiEngine.send_rpn(device, 0, 6, lowerZoneLastMemberChannel());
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
							if (announce) {
								midiEngine.send_rpn(device, 15, 6, 15 - upperZoneLastMemberChannel());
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

bool portWorthWriting(const Device& device, Direction direction) {
	const deluge::midi::MpeZones& zones = device.group().zones(direction);
	return zones.lower_last_member() || zones.upper_last_member() != 15;
}

uint8_t zoneBendRange(const deluge::midi::GroupProtocol& group, deluge::midi::Zone zone, int32_t whichBendRange) {
	return group.expression(Direction::In).zone_bend_range(zone, bendRangeKindOf(whichBendRange));
}

uint8_t channelBendRange(const deluge::midi::GroupProtocol& group, int32_t channel) {
	return group.expression(Direction::In).channel_bend_range(static_cast<uint8_t>(channel));
}
