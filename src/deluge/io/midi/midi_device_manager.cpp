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

#include "io/midi/midi_device_manager.h"
#include "board_config.h" // PLACE_SDRAM_TEXT: connect, disconnect, boot and settings paths
#include "definitions_cxx.hpp"
#include "deluge/deluge.h" // setTimeUSBInitializationEnds (app-owned popup-suppression window)
#include "gui/l10n/l10n.h"
#include "gui/l10n/strings.h"
#include "hid/display/display.h"
#include "io/debug/log.h"
#include "io/file.hpp"
#include "io/midi/device_app.h"
#include "io/midi/device_specific/specific_midi_device.h"
#include "io/midi/learned_midi.h"
#include "io/midi/mapping_index_stale.h"
#include "io/midi/midi_device.h"
#include "io/midi/midi_engine.h"
#include "libdeluge/midi_io.h"      // deluge_midi_init/_usb_port, deluge_midi_poll_usb_host_event
#include "libdeluge/timed_output.h" // deluge_midi_write_room
#include "mem_functions.h"
#include "memory/general_memory_allocator.h"
#include "memory/heaps.h"
#include "midi/connection.h"
#include "midi/device.h"
#include "midi/endpoint.h"
#include "midi/protocol/expression_config.h"
#include "midi/protocol/group_protocol.h"
#include "midi/protocol/mpe_zones.h"
#include "project/midi_command.h"
#include "project/midi_device_ref.h"
#include "storage/byte_channel.h"
#include "storage/existence_policy.h"
#include "storage/storage_manager.h"
#include "util/containers.h"
#include "util/exceptions.h"
#include "util/misc.h"
#include "util/notify.h"
#include "util/sound_menu_open.h"
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <new>
#include <optional>
#include <string_view>
#include <strings.h>
#include <utility>

#pragma GCC diagnostic push
// This is supported by GCC and other compilers should error (not warn), so turn off for this file
#pragma GCC diagnostic ignored "-Winvalid-offsetof"

#define SETTINGS_FOLDER "SETTINGS"

PLACE_SDRAM_BSS ConnectedUSBMIDIDevice connectedUSBMIDIDevices[DELUGE_USB_NUM_CONTROLLERS][MAX_NUM_USB_MIDI_DEVICES];
PLACE_SDRAM_BSS ConnectedUSBMIDIDevice peripheralConnections[DELUGE_USB_NUM_CONTROLLERS];

namespace MIDIDeviceManager {

using deluge::midi::Device;
using deluge::midi::UpstreamPort;

using deluge::midi::Endpoint;

deluge::fast_vector<Endpoint*> hostedEndpoints;

/// Comparator maintaining hostedEndpoints' case-insensitive sort by name
static bool endpointNameLess(Endpoint* endpoint, char const* name) {
	return strcasecmp(endpoint->name().c_str(), name) < 0;
}

namespace {
/// Puts @p endpoint where its name sorts. The vector has room: it was in it, or a slot was reserved.
void insertSorted(Endpoint* endpoint) {
	hostedEndpoints.insert(
	    std::lower_bound(hostedEndpoints.begin(), hostedEndpoints.end(), endpoint->name().c_str(), endpointNameLess),
	    endpoint);
}
} // namespace

namespace {
/// DIN's endpoint: one port, which sends and hears everything.
Endpoint makeDinEndpoint() {
	Endpoint din{deluge::midi::EndpointKind::Din, "DIN", 0, 0};
	din.set_port(0, &dinMIDIPorts);
	return din;
}
} // namespace

PLACE_SDRAM_BSS Endpoint dinEndpoint = makeDinEndpoint();

namespace {
/// DIN, routed to the DIN port: it is always connected.
Device dinDevice() {
	Device device = Device::din(dinEndpoint, midiEngine.midiThru);
	(void)device.routes().add({.port = DELUGE_MIDI_DIN, .group = 0, .may_send = true});
	return device;
}
} // namespace

bool differentiatingInputsByDevice = true;

// This class represents a thing you can send midi too,
// the virtual cable is an implementation detail
namespace {
/// The computer's endpoint: its three ports, the SysEx one for tools only.
Endpoint makeComputerEndpoint() {
	Endpoint computer{deluge::midi::EndpointKind::UsbUpstream, "Computer", 0, 0};
	computer.set_port(0, &upstreamUSBMIDICable1);
	computer.set_port(1, &upstreamUSBMIDICable2);
	computer.set_port(2, &upstreamUSBMIDICable3);
	computer.set_policy(static_cast<uint8_t>(UpstreamPort::Sysex),
	                    {.sends = deluge::midi::Sends::RepliesOnly, .hears = deluge::midi::Hears::SysexOnly});
	return computer;
}
} // namespace

PLACE_SDRAM_BSS Endpoint computerEndpoint = makeComputerEndpoint();
PLACE_SDRAM_BSS Device upstreamUSBMIDICable1 =
    Device::upstream(computerEndpoint, UpstreamPort::Midi, midiEngine.midiThru);
PLACE_SDRAM_BSS Device upstreamUSBMIDICable2 =
    Device::upstream(computerEndpoint, UpstreamPort::Mpe, midiEngine.midiThru);
PLACE_SDRAM_BSS Device upstreamUSBMIDICable3 =
    Device::upstream(computerEndpoint, UpstreamPort::Sysex, midiEngine.midiThru);
// The computer sees DELUGE_USB_MIDI_DEVICE_PORTS ports: cable 0 (MIDI), cable 1 (MPE) and cable 2 (SysEx, for tools)
static_assert(DELUGE_USB_MIDI_DEVICE_PORTS == 3, "upstreamUSBMIDICable1, 2 and 3 are the ports the computer sees");
PLACE_SDRAM_BSS Device dinMIDIPorts = dinDevice();

namespace {
// The live groups that outlive their connections: DIN's, and each controller's computer ports'. Plain objects, made
// before init() attaches them, as the devices are.
PLACE_SDRAM_DATA deluge::midi::GroupProtocol dinLiveGroup; // a group starts with bend ranges and zones: not zeros
PLACE_SDRAM_DATA deluge::midi::GroupProtocol computerLiveGroups[DELUGE_USB_NUM_CONTROLLERS]
                                                               [DELUGE_USB_MIDI_DEVICE_PORTS];
} // namespace

PLACE_SDRAM_BSS deluge::midi::Connection dinConnection; // its port is set by init()

deluge::midi::GroupProtocol& dinGroup() {
	return dinLiveGroup;
}

deluge::midi::GroupProtocol& computerGroup(int32_t controller, UpstreamPort port) {
	return computerLiveGroups[controller][std::to_underlying(port)];
}

deluge::midi::GroupProtocol* groupOn(const Device& device, deluge::midi::Route route) {
	switch (device.kind()) {
	case deluge::midi::DeviceKind::Din:
		return route.port == dinConnection.port() ? &dinGroup() : nullptr;
	case deluge::midi::DeviceKind::UsbUpstream:
		for (int32_t ip = 0; ip < DELUGE_USB_NUM_CONTROLLERS; ip++) {
			if (peripheralConnections[ip].connection.port() == route.port) {
				return &computerGroup(ip, device.upstream_port());
			}
		}
		return nullptr;
	case deluge::midi::DeviceKind::UsbDownstream:
		for (auto& controller : connectedUSBMIDIDevices) {
			for (ConnectedUSBMIDIDevice& slot : controller) {
				if (slot.connection.port() != route.port) {
					continue;
				}
				const deluge::midi::Connection::Cable* found = slot.connection.cable(route.group);
				return found != nullptr && found->device == &device ? found->group : nullptr;
			}
		}
		return nullptr;
	}
	return nullptr;
}

PLACE_SDRAM_TEXT void setPortZones(Device& device, deluge::midi::Direction direction, uint8_t lower_last,
                                   uint8_t upper_last) {
	(void)device.expression_config().set_zones(direction, lower_last, upper_last);
	forEachConnectedGroup(
	    device, [&](deluge::midi::GroupProtocol& group) { (void)group.set_zones(direction, lower_last, upper_last); });
}

uint8_t lowestLastMemberChannelOfLowerZoneOnConnectedOutput = 15;
uint8_t highestLastMemberChannelOfUpperZoneOnConnectedOutput = 0;

PLACE_SDRAM_TEXT void init() {
	// Assign each device slot its boundary MIDI port, then initialise the MIDI
	// transport. Runs before the USB stack is opened, so the ports are valid
	// before any send/receive can use them.
	for (int32_t ip = 0; ip < DELUGE_USB_NUM_CONTROLLERS; ip++) {
		for (int32_t d = 0; d < MAX_NUM_USB_MIDI_DEVICES; d++) {
			connectedUSBMIDIDevices[ip][d].connection.set_port(deluge_midi_usb_host_port(d));
		}
		peripheralConnections[ip].connection.set_port(deluge_midi_usb_peripheral_port());
		// The computer's ports' live groups start from their ports' configurations
		forEachComputerPort(
		    [ip](Device& port) { (void)computerGroup(ip, port.upstream_port()).configure(port.expression_config()); });
	}
	// DIN is always connected
	(void)dinGroup().configure(dinMIDIPorts.expression_config());
	const std::array<deluge::midi::Connection::Cable, 1> din{
	    {{.device = &dinMIDIPorts, .group = &dinGroup(), .may_send = true}}};
	dinConnection.set_port(DELUGE_MIDI_DIN);
	dinConnection.attach(dinEndpoint, din);
	deluge_midi_init();
}

// Gets called within UITimerManager, which may get called during SD card routine.
void slowRoutine() {
	// Drain USB host enumeration events from the BSP (pull-based: the USB host
	// stack records them, we poll here) and surface them as console popups. The
	// app owns the display + localization and the post-hub-attach popup-
	// suppression window — the USB stack no longer does any UI itself.
	for (DelugeUsbHostEvent usbEvent = deluge_midi_poll_usb_host_event(); usbEvent != DELUGE_USB_HOST_NONE;
	     usbEvent = deluge_midi_poll_usb_host_event()) {
		switch (usbEvent) {
		case DELUGE_USB_HOST_HUB_ATTACHED:
			consoleTextIfAllBootedUp(deluge::l10n::get(deluge::l10n::String::STRING_FOR_USB_HUB_ATTACHED));
			// A hub enumerates many devices at once; suppress the per-device
			// popups for ~2s (was setTimeUSBInitializationEnds(44100 << 1)).
			setTimeUSBInitializationEnds(kSampleRate * 2);
			break;
		case DELUGE_USB_HOST_DEVICE_DETACHED:
			consoleTextIfAllBootedUp(deluge::l10n::get(deluge::l10n::String::STRING_FOR_USB_DEVICE_DETACHED));
			break;
		case DELUGE_USB_HOST_DEVICE_NOT_RECOGNIZED:
			consoleTextIfAllBootedUp(deluge::l10n::get(deluge::l10n::String::STRING_FOR_USB_DEVICE_NOT_RECOGNIZED));
			break;
		case DELUGE_USB_HOST_DEVICES_MAX:
			consoleTextIfAllBootedUp(deluge::l10n::get(deluge::l10n::String::STRING_FOR_USB_DEVICES_MAX));
			break;
		case DELUGE_USB_HOST_NONE:
			break;
		}
	}

	forEachComputerPort(sendMCMsNowIfNeeded); // the SysEx port's policy sends it none

	forEachHostedDevice([](Device& device) {
		sendMCMsNowIfNeeded(device);

		// A device's connect hook runs here, on the routine after it connected
		if (device.attachment().freshly_connected) {
			callSpecificDeviceHook(device, SpecificDeviceHook::HOOK_ON_CONNECTED);
			// Must be set to false here or the hook will run forever
			device.attachment().freshly_connected = false;
		}
	});
}

Endpoint* getOrCreateHostedEndpoint(std::string* name, uint16_t vendorId, uint16_t productId) {
	const bool gotAName = name != nullptr && !name->empty();

	if (gotAName) {
		// By name first
		auto it = std::lower_bound(hostedEndpoints.begin(), hostedEndpoints.end(), name->c_str(), endpointNameLess);
		if (it != hostedEndpoints.end() && strcasecmp((*it)->name().c_str(), name->c_str()) == 0) {
			Endpoint* endpoint = *it;
			// It takes the vendor and product ids, if we have those
			if (vendorId && (endpoint->vendor_id() != vendorId || endpoint->product_id() != productId)) {
				endpoint->set_identity(endpoint->name(), vendorId, productId);
				deluge::markMappingDevicesChanged(); // a binding may name it by these
			}
			return endpoint;
		}
	}

	// Then by vendor and product id
	for (Endpoint* candidate : hostedEndpoints) {
		if (candidate->vendor_id() == vendorId && candidate->product_id() == productId) {
			// It takes the name, if we got one and it's different
			if (gotAName && candidate->name() != *name) {
				std::erase(hostedEndpoints, candidate);
				candidate->set_identity(*name, vendorId, productId);
				insertSorted(candidate);
				deluge::midi::refresh_port_names(*candidate);
				deluge::markMappingDevicesChanged(); // a binding may name it by this
			}
			return candidate;
		}
	}

	try {
		hostedEndpoints.reserve(hostedEndpoints.size() + 1);
	} catch (deluge::exception&) {
		return nullptr;
	}
	void* memory = deluge::memory::alloc_fast(sizeof(Endpoint));
	if (memory == nullptr) {
		return nullptr;
	}
	auto* endpoint = new (memory)
	    Endpoint(deluge::midi::EndpointKind::UsbDownstream, gotAName ? *name : std::string{}, vendorId, productId);
	insertSorted(endpoint); // room reserved above, so this can't throw
	return endpoint;
}

Device* getOrCreateHostedPort(Endpoint& endpoint, uint8_t port) {
	if (port >= Endpoint::kMaxPorts) {
		return nullptr;
	}
	if (Device* device = endpoint.ports()[port]) {
		return device;
	}
	// Every hosted device is the same data; a specific one (a LUMI Keys) is told of its hooks by its ids
	void* memory = deluge::memory::alloc_fast(sizeof(Device));
	if (memory == nullptr) {
		return nullptr;
	}
	auto* device = new (memory) Device(Device::hosted(endpoint, port, midiEngine.midiThru));
	endpoint.set_port(port, device);
	deluge::midi::refresh_port_names(endpoint); // a second port renames the first
	deluge::markMappingDevicesChanged();        // a binding naming it now has a device
	return device;
}

Device* getOrCreateHostedMIDIDeviceFromDetails(std::string* name, uint16_t vendorId, uint16_t productId, uint8_t port) {
	Endpoint* endpoint = getOrCreateHostedEndpoint(name, vendorId, productId);
	return endpoint != nullptr ? getOrCreateHostedPort(*endpoint, port) : nullptr;
}

void recountSmallestMPEZonesForCable(Device& cable) {
	if (!cable.attachment().slots) {
		return;
	}

	const deluge::midi::MpeZones& out = cable.expression_config().zones(deluge::midi::Direction::Out);
	if (out.lower_last_member() && out.lower_last_member() < lowestLastMemberChannelOfLowerZoneOnConnectedOutput) {
		lowestLastMemberChannelOfLowerZoneOnConnectedOutput = out.lower_last_member();
	}

	if (out.upper_last_member() != 15
	    && out.upper_last_member() > highestLastMemberChannelOfUpperZoneOnConnectedOutput) {
		highestLastMemberChannelOfUpperZoneOnConnectedOutput = out.upper_last_member();
	}
}

void recountSmallestMPEZones() {
	lowestLastMemberChannelOfLowerZoneOnConnectedOutput = 15;
	highestLastMemberChannelOfUpperZoneOnConnectedOutput = 0;

	// Only the outputs the Deluge sends music to: a port for tools, or one it sends nothing, narrows no other's zones
	const auto count = [](Device& device) {
		if (device.policy().sends == deluge::midi::Sends::Everything) {
			recountSmallestMPEZonesForCable(device);
		}
	};
	forEachComputerPort(count);
	count(dinMIDIPorts);
	forEachHostedDevice(count);
}

void connectedNow(Device& device, int32_t midiDeviceNum) {
	device.attachment().slots |= (1 << midiDeviceNum);
	device.attachment().mcm_countdown = 2;
}

void sendMCMsNowIfNeeded(Device& device) {
	uint8_t& countdown = device.attachment().mcm_countdown;
	if (countdown) {
		countdown--;
		if (!countdown) {
			midiEngine.announce_output_zones(device);
		}
	}
}

void forgetHeldNotes() {
	const auto forget = [](deluge::midi::GroupProtocol& group) { group.forget_held(); };
	forEachComputerPort([&](Device& port) { forEachConnectedGroup(port, forget); });
	forEachConnectedGroup(dinMIDIPorts, forget);
	forEachHostedDevice([&](Device& device) { forEachConnectedGroup(device, forget); });
}

// A device takes one route per slot it is connected through, so a route is never dropped for want of room
static_assert(deluge::midi::Routes::kMaxRoutes >= MAX_NUM_USB_MIDI_DEVICES);

PLACE_SDRAM_TEXT void configuredAsPeripheral(int32_t ip) {
	// The computer's connection carries all the upstream ports, each on the cable of its index, with its live group
	deluge::midi::Connection& connection = peripheralConnections[ip].connection;
	std::array<deluge::midi::Connection::Cable, DELUGE_USB_MIDI_DEVICE_PORTS> cables{};
	forEachComputerPort([&](Device& port) {
		const uint8_t cable = port.port();
		cables[cable] = {.device = &port, .group = &computerGroup(ip, port.upstream_port()), .may_send = true};
		(void)port.routes().add({.port = connection.port(), .group = cable, .may_send = true});
		connectedNow(port, 0);
	});
	connection.attach(computerEndpoint, cables);
	recountSmallestMPEZones();
	deluge::markMappingDevicesChanged();
}

PLACE_SDRAM_TEXT void detachedAsPeripheral(int32_t ip) {
	deluge::midi::Connection& connection = peripheralConnections[ip].connection;
	forEachComputerPort([&](Device& port) {
		port.attachment().slots = 0;
		port.routes().remove_on(connection.port());
		// The live group outlives the computer going; what it was in the middle of does not
		deluge::midi::GroupProtocol& live = computerGroup(ip, port.upstream_port());
		live.forget_sysex(); // a SysEx begun before the detach never ends
		live.forget_held();  // no note-off comes for a note held when it went
		// A SysEx request it queued is answered nowhere, as when the reply had no route (its RPN state and reply ID
		// stay: the group does)
		midiEngine.connection_gone(live);
	});
	connection.detach();

	recountSmallestMPEZones();
	deluge::markMappingDevicesChanged();
}

Device* getOrCreateHostedPortFromDetails(std::string* name, uint16_t vendorId, uint16_t productId,
                                         std::optional<uint8_t> host_port) {
	Endpoint* endpoint = getOrCreateHostedEndpoint(name, vendorId, productId);
	if (endpoint == nullptr) {
		return nullptr;
	}
	if (host_port) {
		endpoint->set_multi_port();
	}
	const uint8_t port = host_port ? static_cast<uint8_t>(*host_port - 1) : 0;
	return getOrCreateHostedPort(*endpoint, port);
}

std::optional<uint8_t> savedHostPort(const Device& device, bool any_port) {
	if (any_port || device.kind() != deluge::midi::DeviceKind::UsbDownstream || !device.endpoint().multi_port()) {
		return std::nullopt;
	}
	return static_cast<uint8_t>(device.port() + 1);
}

DeviceRef readDeviceReferenceFromFile(Deserializer& reader) {
	uint16_t vendorId = 0;
	uint16_t productId = 0;
	std::optional<uint8_t> hostPort;
	std::string name;
	Device* device = nullptr;

	char const* tagName;
	reader.match('{'); // descend into the <device> object (needed for JSON; a no-op in XML)
	while (*(tagName = reader.readNextTagOrAttributeName())) {
		if (!strcmp(tagName, "vendorId")) {
			vendorId = reader.readTagOrAttributeValueHex(0);
		}
		else if (!strcmp(tagName, "productId")) {
			productId = reader.readTagOrAttributeValueHex(0);
		}
		else if (!strcmp(tagName, "name")) {
			reader.readTagOrAttributeValueString(name);
		}
		else if (!strcmp(tagName, "hostPort")) {
			const int32_t number = reader.readTagOrAttributeValueInt();
			if (number >= 1 && number <= deluge::project::kMaxHostPort) {
				hostPort = static_cast<uint8_t>(number);
			}
		}
		else if (!strcmp(tagName, "port")) {
			char const* port = reader.readTagOrAttributeValue();
			if (!strcmp(port, "upstreamUSB")) {
				device = &upstreamUSBMIDICable1;
			}
			else if (!strcmp(port, "upstreamUSB2")) {
				device = &upstreamUSBMIDICable2;
			}
			else if (!strcmp(port, "upstreamUSB3")) {
				device = &upstreamUSBMIDICable3;
			}
			else if (!strcmp(port, "din")) {
				device = &dinMIDIPorts;
			}
		}

		reader.exitTag();
	}
	reader.match('}'); // close the <device> object

	if (device) {
		return {.device = device};
	}
	// A hosted device: the port named, else (saved before ports were told apart) any port of it
	if (!name.empty() || vendorId) {
		return {.device = getOrCreateHostedPortFromDetails(&name, vendorId, productId, hostPort),
		        .any_port = !hostPort};
	}
	return {};
}

// Flash keeps a hosted device's USB ids only, never its port: read back, it means any port of the device
static Device* readCableFromFlash(uint8_t const* memory) {
	uint16_t vendorId = *(uint16_t const*)memory;

	Device* cable;

	if (vendorId == VENDOR_ID_NONE) {
		cable = nullptr;
	}
	else if (vendorId == VENDOR_ID_UPSTREAM_USB) {
		cable = &upstreamUSBMIDICable1;
	}
	else if (vendorId == VENDOR_ID_UPSTREAM_USB2) {
		cable = &upstreamUSBMIDICable2;
	}
	else if (vendorId == VENDOR_ID_UPSTREAM_USB3) {
		cable = &upstreamUSBMIDICable3;
	}
	else if (vendorId == VENDOR_ID_DIN) {
		cable = &dinMIDIPorts;
	}
	else {
		uint16_t productId = *(uint16_t const*)(memory + 2);
		cable = getOrCreateHostedMIDIDeviceFromDetails(nullptr, vendorId, productId);
	}

	return cable;
}

void readDeviceReferenceFromFlash(GlobalMIDICommand whichCommand, uint8_t const* memory) {
	LearnedMIDI& command = midiEngine.globalMIDICommands[util::to_underlying(whichCommand)];
	command.cable = readCableFromFlash(memory);
	command.any_port = command.cable != nullptr && command.cable->kind() == deluge::midi::DeviceKind::UsbDownstream;
}

void writeDeviceReferenceToFlash(GlobalMIDICommand whichCommand, uint8_t* memory) {
	if (midiEngine.globalMIDICommands[util::to_underlying(whichCommand)].cable) {
		writeDeviceToFlash(*midiEngine.globalMIDICommands[util::to_underlying(whichCommand)].cable, memory);
	}
}

// Read-only counterpart of the MIDI-follow device references that lived in flash before c1.3 moved those settings
// into MIDIFollow.XML. Only used by the one-time migration in FlashStorage::readSettings() - we never write these
// bytes again.
void readMidiFollowDeviceReferenceFromFlash(MIDIFollowChannelType whichType, uint8_t const* memory) {
	LearnedMIDI& channel = midiEngine.midiFollowChannelType[util::to_underlying(whichType)];
	channel.cable = readCableFromFlash(memory);
	channel.any_port = channel.cable != nullptr && channel.cable->kind() == deluge::midi::DeviceKind::UsbDownstream;
}

/// @brief `writeDevicesToFile`'s body, run where blocking on the card is legal.
void writeDevicesInline();
/// @brief `readDevicesFromFile`'s body, run where blocking on the card is legal.
void readDevicesInline();
/// @brief Walk an already-opened document into the in-memory device table.
///
/// Shared by both arms: the inline arm's reader is a file, the channel arm's is the bytes the channel
/// delivered, and neither difference reaches here.
void parseDevices(Deserializer& reader);
/// @brief Write the device table into an already-opened serialiser, file- or memory-backed.
void serialiseDevices(Serializer& writer);
} // namespace MIDIDeviceManager

int ConnectedUSBMIDIDevice::sendBufferSpace() {
	// Bytes of serial MIDI, 3 per packet
	return static_cast<int>(deluge_midi_write_room(connection.port()));
}

#pragma GCC diagnostic pop
