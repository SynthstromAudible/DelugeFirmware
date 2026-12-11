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

#include "io/midi/usb_endpoints.h"
#include "deluge/deluge.h" // usbInitializationPeriodComplete
#include "gui/l10n/strings.h"
#include "io/midi/mapping_index_stale.h"
#include "io/midi/midi_device_manager.h"
#include "io/midi/midi_engine.h"
#include "util/notify.h"
#include <algorithm>
#include <string>
#include <string_view>

namespace deluge::midi {

namespace {

/// The one USB controller the hosted slots hang off.
constexpr int32_t kController = 0;
static_assert(DELUGE_USB_NUM_CONTROLLERS == 1, "the hosted slots are one controller's");

/// Cables a connection holds (ConnectedUSBMIDIDevice::cable).
constexpr uint8_t kMaxCables = 4;

/// Devices that take no MIDI from the Deluge.
bool sent_midi(std::string_view name) {
	return name != "Synthstrom MIDI Foot Controller" && name != "LUMI Keys BLOCK";
}

} // namespace

void UsbEndpoints::poll() {
	for (uint8_t slot = 0; slot < seen_.size(); slot++) {
		DelugeMidiEndpoint endpoint{};
		const uint32_t generation = deluge_midi_usb_host_endpoint(slot, &endpoint) ? endpoint.generation : 0;
		if (generation == seen_[slot]) {
			continue;
		}
		if (seen_[slot] != 0) {
			disconnect(slot);
		}
		seen_[slot] = generation != 0 && connect(slot, endpoint) ? generation : 0;
	}
}

bool UsbEndpoints::connect(uint8_t slot, const DelugeMidiEndpoint& endpoint) {
	const uint8_t cables = std::min(std::max(endpoint.cables_from_device, endpoint.cables_to_device), kMaxCables);
	if (cables == 0) {
		return true; // nothing to read or send
	}
	std::string name{endpoint.name, std::find(std::begin(endpoint.name), std::end(endpoint.name), '\0')};
	Device* device =
	    MIDIDeviceManager::getOrCreateHostedMIDIDeviceFromDetails(&name, endpoint.vendor_id, endpoint.product_id);
	if (device == nullptr) {
		return false; // out of RAM: the next poll tries again
	}

	ConnectedUSBMIDIDevice& connection = connectedUSBMIDIDevices[kController][slot];
	connection.setup();
	connection.maxPortConnected = cables - 1;
	for (uint8_t cable = 0; cable < cables; cable++) {
		connection.cable[cable] = device;
	}
	// A device with no cables towards it (a source) has nothing to send on
	connection.canHaveMIDISent = endpoint.cables_to_device > 0 && sent_midi(device->name());
	(void)device->routes().add({.port = connection.port, .group = 0, .may_send = connection.canHaveMIDISent != 0});

	MIDIDeviceManager::connectedNow(*device, slot);
	MIDIDeviceManager::recountSmallestMPEZones();  // after the device's connection slots are set
	device->connection().freshly_connected = true; // the routine runs its connect hook
	markMappingDevicesChanged();

	// Not while a hub's devices enumerate at once (the app's window after a hub attaches)
	if (usbInitializationPeriodComplete()) {
		std::string text{device->name()};
		text.append(" attached");
		base::notify::notice(text, base::notify::Notice::Kind::Console);
	}
	return true;
}

void UsbEndpoints::disconnect(uint8_t slot) {
	ConnectedUSBMIDIDevice& connection = connectedUSBMIDIDevices[kController][slot];
	for (int32_t cable = 0; cable <= connection.maxPortConnected; cable++) {
		if (Device* device = connection.cable[cable]) {
			device->connection().slots &= ~(1 << slot);
			device->routes().remove_on(connection.port);
			device->group().forget_sysex(); // a SysEx begun before the detach never ends
			device->group().forget_held();  // no note-off comes for a note held when it went
		}
		connection.cable[cable] = nullptr;
	}
	midiEngine.forget_port(connection.port);
	MIDIDeviceManager::recountSmallestMPEZones();
	markMappingDevicesChanged();
	if (usbInitializationPeriodComplete()) {
		base::notify::notice(l10n::String::STRING_FOR_USB_DEVICE_DETACHED, base::notify::Notice::Kind::Console);
	}
}

UsbEndpoints& usb_endpoints() {
	static UsbEndpoints endpoints;
	return endpoints;
}

} // namespace deluge::midi
