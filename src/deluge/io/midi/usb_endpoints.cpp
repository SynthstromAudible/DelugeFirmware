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
#include "base/notify/notice_queue.h"
#include "board_config.h"  // PLACE_SDRAM_TEXT: a unit plugged in or pulled out
#include "deluge/deluge.h" // usbInitializationPeriodComplete
#include "gui/l10n/strings.h"
#include "io/midi/mapping_index_stale.h"
#include "io/midi/midi_device_manager.h"
#include "io/midi/midi_engine.h"
#include "libdeluge/midi_io.h"
#include "memory/heaps.h"
#include "midi/connection.h"
#include "midi/device.h"
#include "midi/endpoint.h"
#include "midi/protocol/expression_config.h"
#include "midi/protocol/group_protocol.h"
#include "midi/protocol/mpe_zones.h"
#include "project/midi_command.h"
#include "project/midi_device_ref.h"
#include "util/notify.h"
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <new>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace deluge::midi {

namespace {

/// The one USB controller the hosted slots hang off.
constexpr int32_t kController = 0;
static_assert(DELUGE_USB_NUM_CONTROLLERS == 1, "the hosted slots are one controller's");
static_assert(deluge::project::kMaxHostPort == deluge::midi::Endpoint::kMaxPorts); // a saved port is a cable

/// Cables a connection holds (ConnectedUSBMIDIDevice::cable): every one an endpoint can report.
constexpr uint8_t kMaxCables = DELUGE_USB_MAX_CABLES;
static_assert(Endpoint::kMaxPorts == kMaxCables, "an endpoint's ports are its cables");

/// What the Deluge sends to and takes from each port of the device named @p name: nothing sent to the devices that
/// take no MIDI from it, everything otherwise.
deluge::midi::PortPolicy policy_of(std::string_view name) {
	const bool sent = name != "Synthstrom MIDI Foot Controller" && name != "LUMI Keys BLOCK";
	return sent ? deluge::midi::PortPolicy{} : deluge::midi::PortPolicy{.sends = deluge::midi::Sends::Nothing};
}

/// Destroys and frees a connection's @p group (none: nothing).
void free_group(GroupProtocol* group) {
	if (group != nullptr) {
		group->~GroupProtocol();
		deluge::memory::dealloc(group);
	}
}

/// The hosted slot behind @p port, if it is one.
std::optional<uint8_t> slot_of(DelugeMidiPort port) {
	for (uint8_t slot = 0; slot < MAX_NUM_USB_MIDI_DEVICES; slot++) {
		if (deluge_midi_usb_host_port(slot) == port) {
			return slot;
		}
	}
	return std::nullopt;
}

} // namespace

void UsbEndpoints::poll() {
	// Every port the app follows, not only deluge_midi_port_count()'s: a board with nothing on it may count none, and
	// what went must still be seen going. DIN is always there.
	for (DelugeMidiPort port = DELUGE_MIDI_DIN + 1; port < seen_.size(); port++) {
		DelugeMidiEndpoint endpoint{};
		const uint32_t generation = deluge_midi_endpoint(port, &endpoint) ? endpoint.generation : 0;
		if (generation == seen_[port]) {
			continue;
		}
		if (seen_[port] != 0) {
			disconnect_port(port);
		}
		seen_[port] = generation != 0 && connect_port(port, endpoint) ? generation : 0;
		// The board serves the port only for the connection accepted: what was sent for another is refused or dropped
		deluge_midi_endpoint_accept(port, seen_[port]);
	}
}

bool UsbEndpoints::computer_connected() const {
	return seen_[deluge_midi_usb_peripheral_port()] != 0;
}

bool UsbEndpoints::connect_port(DelugeMidiPort port, const DelugeMidiEndpoint& endpoint) {
	if (port == deluge_midi_usb_peripheral_port()) {
		// The computer's cables are the Deluge's own upstream devices, whatever it reports (their mapping is 5b2's).
		MIDIDeviceManager::configuredAsPeripheral(kController);
		return true;
	}
	const std::optional<uint8_t> slot = slot_of(port);
	return !slot || connect(*slot, endpoint);
}

void UsbEndpoints::disconnect_port(DelugeMidiPort port) {
	if (port == deluge_midi_usb_peripheral_port()) {
		MIDIDeviceManager::detachedAsPeripheral(kController);
		midiEngine.abandon_peripheral_sysex();
		return;
	}
	if (const std::optional<uint8_t> slot = slot_of(port)) {
		disconnect(*slot);
	}
}

PLACE_SDRAM_TEXT bool UsbEndpoints::connect(uint8_t slot, const DelugeMidiEndpoint& endpoint) {
	const uint8_t cables = std::min(std::max(endpoint.cables_from_device, endpoint.cables_to_device), kMaxCables);
	if (cables == 0) {
		return true; // nothing to read or send
	}
	const auto text_of = [](const char* chars, size_t size) {
		return std::string{chars, std::find(chars, chars + size, '\0')};
	};
	std::string name = text_of(endpoint.name, sizeof(endpoint.name));
	Endpoint* found = MIDIDeviceManager::getOrCreateHostedEndpoint(&name, endpoint.vendor_id, endpoint.product_id);
	if (found == nullptr) {
		return false; // out of RAM: the next poll tries again
	}
	// Its jack names as it reports them now, and whether the Deluge sends it MIDI
	std::array<std::string, kMaxCables> jacks;
	std::array<std::string_view, kMaxCables> jack_views;
	for (uint8_t cable = 0; cable < cables; cable++) {
		jacks[cable] = text_of(endpoint.cable_names[cable], sizeof(endpoint.cable_names[cable]));
		jack_views[cable] = jacks[cable];
	}
	found->set_jack_names(std::span{jack_views.data(), cables});
	found->set_policies(policy_of(found->name()));

	// Every port's device first: out of RAM, nothing of this connection is left behind
	std::array<Device*, kMaxCables> ports{};
	for (uint8_t cable = 0; cable < cables; cable++) {
		ports[cable] = MIDIDeviceManager::getOrCreateHostedPort(*found, cable);
		if (ports[cable] == nullptr) {
			return false; // the next poll tries again; the ports made stay the endpoint's
		}
	}
	refresh_port_names(*found); // the jack names may have changed

	// Each cable's protocol state, its own (two identical units share their ports' devices, not this), starting from
	// the port's saved zones. Out of RAM, none is kept.
	std::array<GroupProtocol*, kMaxCables> groups{};
	for (uint8_t cable = 0; cable < cables; cable++) {
		void* memory = deluge::memory::alloc_fast(sizeof(GroupProtocol), alignof(GroupProtocol));
		if (memory == nullptr) {
			for (GroupProtocol* made : groups) {
				free_group(made);
			}
			return false; // the next poll tries again
		}
		groups[cable] = new (memory) GroupProtocol();
		for (const Direction direction : {Direction::In, Direction::Out}) {
			const MpeZones& saved = ports[cable]->expression_config().zones(direction);
			(void)groups[cable]->set_zones(direction, saved.lower_last_member(), saved.upper_last_member());
		}
	}

	deluge::midi::Connection& connection = connectedUSBMIDIDevices[kController][slot].connection;
	std::array<deluge::midi::Connection::Cable, kMaxCables> links{};
	for (uint8_t cable = 0; cable < cables; cable++) {
		Device& device = *ports[cable];
		const bool may_send = cable < endpoint.cables_to_device;
		links[cable] = {.device = &device, .group = groups[cable], .may_send = may_send};
		(void)device.routes().add({.port = connection.port(), .group = cable, .may_send = may_send});
		MIDIDeviceManager::connectedNow(device, slot);
	}
	connection.attach(*found, std::span{links}.first(cables));
	MIDIDeviceManager::recountSmallestMPEZones();    // after the devices' connection slots are set
	ports[0]->attachment().freshly_connected = true; // the routine runs the endpoint's connect hook, once
	markMappingDevicesChanged();

	// Not while a hub's devices enumerate at once (the app's window after a hub attaches)
	if (usbInitializationPeriodComplete()) {
		std::string text{found->name()};
		text.append(" attached");
		base::notify::notice(text, base::notify::Notice::Kind::Console);
	}
	return true;
}

PLACE_SDRAM_TEXT void UsbEndpoints::disconnect(uint8_t slot) {
	deluge::midi::Connection& connection = connectedUSBMIDIDevices[kController][slot].connection;
	std::array<GroupProtocol*, kMaxCables> groups{};
	for (uint8_t cable = 0; cable < connection.cable_count(); cable++) {
		const deluge::midi::Connection::Cable* link = connection.cable(cable);
		if (link == nullptr) {
			continue;
		}
		link->device->attachment().slots &= ~(1 << slot);
		link->device->routes().remove_on(connection.port());
		// Its own SysEx in progress and held notes go with it: no end or note-off comes for them
		if (link->group != nullptr) {
			midiEngine.connection_gone(*link->group); // nothing queued keeps it
		}
		groups[cable] = link->group;
	}
	const uint8_t port = connection.port();
	connection.detach();
	for (GroupProtocol* group : groups) {
		free_group(group);
	}
	midiEngine.forget_port(port);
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
