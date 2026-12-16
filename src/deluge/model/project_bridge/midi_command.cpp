/*
 * Copyright © 2026 Synthstrom Audible Limited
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

#include "model/project_bridge/midi_command.h"

#include "io/midi/learned_midi.h"
#include "io/midi/midi_device.h"
#include "io/midi/midi_device_manager.h"
#include "midi/device.h"
#include "project/midi_command.h"
#include "project/midi_device_ref.h"
#include "storage/storage_manager.h"

#include <cstdint>
#include <optional>
#include <strings.h>
#include <variant>

namespace deluge::bridge {

using deluge::project::MidiCommand;
using deluge::project::MidiDeviceRef;
using deluge::project::MidiDin;
using deluge::project::MidiUsbDownstream;
using deluge::project::MidiUsbUpstream;

std::optional<MidiDeviceRef> reference_of(deluge::midi::Device& cable, bool any_port) {
	if (&cable == &MIDIDeviceManager::dinMIDIPorts) {
		return MidiDin{};
	}
	if (&cable == &MIDIDeviceManager::upstreamUSBMIDICable1) {
		return MidiUsbUpstream{.port = 1};
	}
	if (&cable == &MIDIDeviceManager::upstreamUSBMIDICable2) {
		return MidiUsbUpstream{.port = 2};
	}
	if (&cable == &MIDIDeviceManager::upstreamUSBMIDICable3) {
		return MidiUsbUpstream{.port = 3};
	}
	if (cable.kind() != deluge::midi::DeviceKind::UsbDownstream) {
		return std::nullopt;
	}
	// The endpoint's name, not the port's display name: a reference names the device, then its port
	return MidiUsbDownstream{.name = cable.endpoint().name(),
	                         .vendor_id = cable.vendor_id(),
	                         .product_id = cable.product_id(),
	                         .port = MIDIDeviceManager::savedHostPort(cable, any_port)};
}

namespace {

/// The Deluge's own USB port @p upstream names, numbered as upstream_index numbers it.
deluge::midi::Device& upstream_cable(const MidiUsbUpstream& upstream) {
	switch (deluge::project::upstream_index(upstream)) {
	case 1:
		return MIDIDeviceManager::upstreamUSBMIDICable2;
	case 2:
		return MIDIDeviceManager::upstreamUSBMIDICable3;
	default:
		return MIDIDeviceManager::upstreamUSBMIDICable1;
	}
}

} // namespace

deluge::midi::Device* find_cable(const MidiDeviceRef& reference) {
	if (std::holds_alternative<MidiDin>(reference)) {
		return &MIDIDeviceManager::dinMIDIPorts;
	}
	if (const auto* host = std::get_if<MidiUsbUpstream>(&reference)) {
		return &upstream_cable(*host);
	}
	const auto& device = std::get<MidiUsbDownstream>(reference);
	// The order the device manager resolves a reference in: the endpoint by name first, then by USB ids; then its port
	const auto port_of = [&](const deluge::midi::Endpoint& endpoint) {
		const bool named = device.port && *device.port >= 1 && *device.port <= deluge::project::kMaxHostPort;
		return endpoint.ports()[named ? *device.port - 1 : 0];
	};
	if (!device.name.empty()) {
		for (const deluge::midi::Endpoint* candidate : MIDIDeviceManager::hostedEndpoints) {
			if (strcasecmp(candidate->name().c_str(), device.name.c_str()) == 0) {
				return port_of(*candidate);
			}
		}
	}
	for (const deluge::midi::Endpoint* candidate : MIDIDeviceManager::hostedEndpoints) {
		if (candidate->vendor_id() == device.vendor_id && candidate->product_id() == device.product_id) {
			return port_of(*candidate);
		}
	}
	return nullptr;
}

deluge::midi::Device* cable_for(const MidiDeviceRef& reference) {
	if (deluge::midi::Device* cable = find_cable(reference)) {
		return cable;
	}
	const auto* device = std::get_if<MidiUsbDownstream>(&reference);
	if (device == nullptr) {
		return nullptr; // unreachable: find_cable always finds DIN and the Deluge's own ports
	}
	std::string name = device->name;
	return MIDIDeviceManager::getOrCreateHostedPortFromDetails(&name, device->vendor_id, device->product_id,
	                                                           device->port);
}

LearnedMIDI field_of(const MidiCommand& command) {
	LearnedMIDI learned = learned_of(command);
	if (command.device) {
		learned.cable = cable_for(*command.device);
		learned.any_port = any_port_of(*command.device);
	}
	return learned;
}

LearnedMIDI learned_of(const MidiCommand& command) {
	LearnedMIDI learned;
	learned.channelOrZone = command.channel_or_zone;
	learned.noteOrCC = command.note_or_cc;
	learned.cable = command.device ? find_cable(*command.device) : nullptr;
	learned.any_port = command.device && any_port_of(*command.device);
	return learned;
}

MidiCommand command_of(const LearnedMIDI& learned) {
	MidiCommand command{.channel_or_zone = learned.channelOrZone, .note_or_cc = learned.noteOrCC};
	if (learned.cable != nullptr) {
		command.device = reference_of(*learned.cable, learned.any_port);
	}
	return command;
}

bool matches(const MidiCommand& command, deluge::midi::Device& from, int32_t channel, int32_t noteOrCC) {
	if (noteOrCC != command.note_or_cc || channel != command.channel_or_zone) {
		return false;
	}
	if (!MIDIDeviceManager::differentiatingInputsByDevice || !command.device) {
		return true;
	}
	const deluge::midi::Device* cable = find_cable(*command.device);
	return cable != nullptr && deluge::midi::matches_input(cable, any_port_of(*command.device), from);
}

void write_reference(Serializer& writer, char const* tagName, const MidiDeviceRef& reference) {
	writer.writeOpeningTagBeginning(tagName);
	if (std::holds_alternative<MidiDin>(reference)) {
		writer.writeAttribute("port", "din", false);
	}
	else if (const auto* host = std::get_if<MidiUsbUpstream>(&reference)) {
		writer.writeAttribute(
		    "port", deluge::project::kUpstreamPortWords[deluge::project::upstream_index(*host)].data(), false);
	}
	else {
		const auto& device = std::get<MidiUsbDownstream>(reference);
		writer.writeAttribute("name", device.name.c_str());
		writer.writeAttributeHex("vendorId", device.vendor_id, 4);
		writer.writeAttributeHex("productId", device.product_id, 4);
		if (device.port) {
			writer.writeAttribute("hostPort", *device.port);
		}
	}
	writer.closeTag();
}

void write_command(Serializer& writer, char const* tagName, const MidiCommand& command, int32_t midiMessageType) {
	if (!command.contains_something()) {
		return;
	}
	LearnedMIDI attributes =
	    learned_of(MidiCommand{.channel_or_zone = command.channel_or_zone, .note_or_cc = command.note_or_cc});
	writer.writeOpeningTagBeginning(tagName);
	attributes.writeAttributesToFile(writer, midiMessageType);
	if (command.device) {
		writer.writeOpeningTagEnd();
		write_reference(writer, "device", *command.device);
		writer.writeClosingTag(tagName);
	}
	else {
		writer.closeTag();
	}
}

} // namespace deluge::bridge
