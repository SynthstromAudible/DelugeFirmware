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
#include "definitions_cxx.hpp"
#include "deluge/deluge.h" // setTimeUSBInitializationEnds (app-owned popup-suppression window)
#include "gui/l10n/l10n.h"
#include "gui/l10n/strings.h"
#include "hid/display/display.h"
#include "io/debug/log.h"
#include "io/file.hpp"
#include "io/midi/device_app.h"
#include "io/midi/device_specific/specific_midi_device.h"
#include "io/midi/mapping_index_stale.h"
#include "io/midi/midi_device.h"
#include "io/midi/midi_engine.h"
#include "libdeluge/midi_io.h"      // deluge_midi_init/_usb_port, deluge_midi_poll_usb_host_event
#include "libdeluge/timed_output.h" // deluge_midi_write_room
#include "mem_functions.h"
#include "memory/general_memory_allocator.h"
#include "project/midi_command.h"
#include "storage/byte_channel.h"
#include "storage/existence_policy.h"
#include "storage/storage_manager.h"
#include "util/misc.h"
#include "util/notify.h"
#include "util/sound_menu_open.h"
#include <algorithm>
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
#define MIDI_DEVICES_XML "SETTINGS/MIDIDevices.XML"
/// Where the file lived before c1.3, at the card root. Migrated into the path above on a read that
/// finds nothing there.
#define LEGACY_MIDI_DEVICES_XML "MIDIDevices.XML"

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
/// DIN, routed to the DIN port: it is always connected.
Device dinDevice() {
	Device device = Device::din(midiEngine.midiThru);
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

uint8_t lowestLastMemberChannelOfLowerZoneOnConnectedOutput = 15;
uint8_t highestLastMemberChannelOfUpperZoneOnConnectedOutput = 0;

bool anyChangesToSave = false;

void init() {
	// Assign each device slot its boundary MIDI port, then initialise the MIDI
	// transport. Runs before the USB stack is opened, so the ports are valid
	// before any send/receive can use them.
	for (int32_t ip = 0; ip < DELUGE_USB_NUM_CONTROLLERS; ip++) {
		for (int32_t d = 0; d < MAX_NUM_USB_MIDI_DEVICES; d++) {
			connectedUSBMIDIDevices[ip][d].port = deluge_midi_usb_host_port(d);
		}
		peripheralConnections[ip].port = deluge_midi_usb_peripheral_port();
	}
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
		if (device.connection().freshly_connected) {
			callSpecificDeviceHook(device, SpecificDeviceHook::HOOK_ON_CONNECTED);
			// Must be set to false here or the hook will run forever
			device.connection().freshly_connected = false;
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
	if (!cable.connection().slots) {
		return;
	}

	const deluge::midi::MpeZones& out = cable.group().zones(deluge::midi::Direction::Out);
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
	device.connection().slots |= (1 << midiDeviceNum);
	device.connection().mcm_countdown = 2;
}

void sendMCMsNowIfNeeded(Device& device) {
	uint8_t& countdown = device.connection().mcm_countdown;
	if (countdown) {
		countdown--;
		if (!countdown) {
			midiEngine.announce_output_zones(device);
		}
	}
}

void forgetHeldNotes() {
	forEachComputerPort([](Device& port) { port.group().forget_held(); });
	dinMIDIPorts.group().forget_held();
	forEachHostedDevice([](Device& device) {
		forEachConnectedGroup(device, [](deluge::midi::GroupProtocol& group) { group.forget_held(); });
	});
}

// A device takes one route per slot it is connected through, so a route is never dropped for want of room
static_assert(deluge::midi::Routes::kMaxRoutes >= MAX_NUM_USB_MIDI_DEVICES);

void configuredAsPeripheral(int32_t ip) {
	// The computer's connection carries all the upstream cables
	ConnectedUSBMIDIDevice* connectedDevice = &peripheralConnections[ip];

	connectedDevice->setup();
	// Each port on its own cable, its index on the endpoint
	forEachComputerPort([&](Device& port) {
		const uint8_t cable = port.port();
		connectedDevice->cable[cable] = &port;
		(void)port.routes().add({.port = connectedDevice->port, .group = cable, .may_send = true});
		connectedNow(port, 0);
		connectedDevice->maxPortConnected = std::max<int32_t>(connectedDevice->maxPortConnected, cable);
	});
	recountSmallestMPEZones();
	deluge::markMappingDevicesChanged();
}

void detachedAsPeripheral(int32_t ip) {
	// will need to reset all devices if more are added
	int32_t ports = peripheralConnections[ip].maxPortConnected;
	for (int32_t i = 0; i <= ports; i++) {
		peripheralConnections[ip].cable[i] = nullptr;
	}
	forEachComputerPort([&](Device& port) {
		port.connection().slots = 0;
		port.routes().remove_on(peripheralConnections[ip].port);
		port.group().forget_sysex(); // a SysEx begun before the detach never ends
		port.group().forget_held();  // no note-off comes for a note held when it went
	});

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
	if (any_port || device.kind() != deluge::midi::DeviceKind::UsbDownstream || device.endpoint() == nullptr
	    || !device.endpoint()->multi_port()) {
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
/// @brief `deluge::storage::bytes::ParseFn` for @ref parseDevices.
void parseDevicesBytes(void* ctx, char* bytes, uint32_t len);

/// @brief Whether any port or hosted device has settings worth putting in the file.
///
/// Factored out of `writeDevicesInline` so the dispatcher can ask it before choosing an arm: a
/// "nothing worth writing" answer means DELETE the file, and this channel carries no unlink.
bool anythingWorthWriting() {
	if (deviceWorthWriting(dinMIDIPorts) || deviceWorthWriting(upstreamUSBMIDICable1)
	    || deviceWorthWriting(upstreamUSBMIDICable2)) {
		return true;
	}
	bool worth = false;
	forEachHostedDevice([&worth](const Device& device) { worth = worth || deviceWorthWriting(device); });
	return worth;
}

void writeDevicesToFile() {
	if (deluge::storage::bytes::usingByteChannel() && anyChangesToSave && !anythingWorthWriting()) {
		// Nothing worth keeping: remove the file -- the unlink the inline arm below makes inline, carried by the
		// channel instead. A file that is already gone counts as removed.
		if (deluge::storage::bytes::submitUnlink(MIDI_DEVICES_XML)) {
			anyChangesToSave = false;
			return;
		}
	}
	if (deluge::storage::bytes::usingByteChannel() && anyChangesToSave && anythingWorthWriting()) {
		// Serialise into memory -- no card contact at all -- and hand the bytes over. The serialiser
		// dies at the end of this scope, which is safe because `submitWrite` copies.
		XMLSerializer writer;
		writer.setMemoryBased();
		writer.write(StorageManager::kXmlDocumentHead); // the inline arm gets this from createXMLFile
		serialiseDevices(writer);
		if (deluge::storage::bytes::submitWrite(MIDI_DEVICES_XML, writer.getBufferPtr(),
		                                        static_cast<uint32_t>(writer.bytesWritten()))) {
			// Cleared here rather than on the collect, for the reason `PerformanceView` gives: the
			// flag means "the table in memory matches what we last asked to be stored", and the ask
			// has happened.
			anyChangesToSave = false;
			return;
		}
		// Not taken: too large for the channel (a busy channel queues instead). The body below runs only where
		// blocking is legal; after boot it is refused and nothing is written.
	}
	// A refusal leaves `anyChangesToSave` set, so the next save retries.
	(void)deluge::storage::bytes::runDuringBoot([](void*) { writeDevicesInline(); }, nullptr);
}

void writeDevicesInline() {
	deluge::storage::bytes::noteIoTier(deluge::storage::bytes::IoTier::Settings);
	if (!anyChangesToSave) {
		return;
	}
	anyChangesToSave = false;

	if (!anythingWorthWriting()) {
		// If still here, nothing worth writing. Delete the file if there was one.
		deluge::io::unlink(MIDI_DEVICES_XML); // May give error, but no real consequence from that.
		return;
	}

	Error error = StorageManager::createXMLFile(MIDI_DEVICES_XML, smSerializer, true);
	if (error != Error::NONE) {
		return;
	}

	serialiseDevices(GetSerializer());
	GetSerializer().closeFileAfterWriting();
}

void serialiseDevices(Serializer& writer) {
	writer.writeOpeningTagBeginning("midiDevices");
	writer.writeFirmwareVersion();
	writer.writeEarliestCompatibleFirmwareVersion("4.0.0");
	writer.writeOpeningTagEnd();

	if (deviceWorthWriting(dinMIDIPorts)) {
		writeDeviceToFile(dinMIDIPorts, writer, "dinPorts");
	}
	if (deviceWorthWriting(upstreamUSBMIDICable1)) {
		writeDeviceToFile(upstreamUSBMIDICable1, writer, "upstreamUSBDevice");
	}
	if (deviceWorthWriting(upstreamUSBMIDICable2)) {
		writeDeviceToFile(upstreamUSBMIDICable2, writer, "upstreamUSBDevice2");
	}

	forEachHostedDevice([&writer](Device& device) {
		if (deviceWorthWriting(device)) {
			writeDeviceToFile(device, writer, "hostedUSBDevice");
		}
		// Stow this for the hook  point later
		callSpecificDeviceHook(device, SpecificDeviceHook::HOOK_ON_WRITE_HOSTED_DEVICE_TO_FILE);
	});

	writer.writeClosingTag("midiDevices");
}

bool successfullyReadDevicesFromFile = false; // We'll only do this one time

void factoryReset(bool showPopup) {
	if (showPopup) {
		deluge::base::notify::notice(deluge::l10n::String::STRING_FOR_RESET_MIDI_DEVICES);
	}

	// May give an error (e.g. no such file), but there is no real consequence from that.
	(void)deluge::io::unlink(MIDI_DEVICES_XML);

	// Back to factory settings, still connected: a computer plugged in keeps its routes until it goes
	const auto reset = [](Device& device, Device factory) {
		factory.routes() = device.routes();
		factory.connection() = device.connection();
		device = std::move(factory);
	};
	reset(upstreamUSBMIDICable1, Device::upstream(computerEndpoint, UpstreamPort::Midi, midiEngine.midiThru));
	reset(upstreamUSBMIDICable2, Device::upstream(computerEndpoint, UpstreamPort::Mpe, midiEngine.midiThru));
	reset(upstreamUSBMIDICable3, Device::upstream(computerEndpoint, UpstreamPort::Sysex, midiEngine.midiThru));
	dinMIDIPorts = dinDevice();

	recountSmallestMPEZones();
	anyChangesToSave = false;
	successfullyReadDevicesFromFile = false;
	readDevicesFromFile();
}

bool readDevicesFromFile(deluge::storage::bytes::DoneFn onDone) {
	if (deluge::storage::bytes::usingByteChannel()) {
		if (successfullyReadDevicesFromFile) {
			return false; // Yup, we only want to do this once -- and nothing was submitted, so nothing will report
		}
		if (deluge::storage::bytes::submitRead(MIDI_DEVICES_XML, LEGACY_MIDI_DEVICES_XML, &parseDevicesBytes,
		                                       /*onAbsent=*/nullptr, nullptr, onDone)) {
			return true;
		}
		// Not taken (a busy channel queues instead): the body below runs only where blocking is legal, which
		// here is nowhere, so the table in memory stands.
	}
	// No blocking arm -- see readSettingsFromFile for why. The device table in memory stands.
	return false;
}

void parseDevicesBytes(void* /*ctx*/, char* bytes, uint32_t len) {
	// `activeDeserializer` goes back on EVERY path, the failed open included -- see
	// `RuntimeFeatureSettings::parseSettingsBytes`, which carries the full reasoning.
	FileDeserializer* previous = activeDeserializer;
	if (StorageManager::openDelugeBuffer(std::span{reinterpret_cast<uint8_t*>(bytes), len}, false, "midiDevices")
	    == Error::NONE) {
		parseDevices(*activeDeserializer);
		successfullyReadDevicesFromFile = true;
	}
	activeDeserializer = previous;
}

void readDevicesInline() {
	deluge::storage::bytes::noteIoTier(deluge::storage::bytes::IoTier::Settings);
	// Blocks on the card, so legal only before boot finishes. Nothing calls this: readDevicesFromFile()
	// has no blocking arm.
	if (successfullyReadDevicesFromFile) {
		return; // Yup, we only want to do this once
	}

	switch (deluge::storage::bootstrap_action(StorageManager::fileExists(MIDI_DEVICES_XML))) {
	case deluge::storage::Bootstrap::Load:
		break; // fall through to parsing, exactly as today

	case deluge::storage::Bootstrap::WriteDefaults: {
		// Genuinely absent: since we changed the file path for the MIDIDevices.XML in c1.3, it's
		// possible that a MIDIDevice file may exist in the root of the SD card; if so, let's move
		// it to the new SETTINGS folder (but first make sure folder exists).
		auto result = deluge::io::mkdir(SETTINGS_FOLDER);
		if (result.has_value() || result.error() == deluge::io::Status::EXISTS) {
			auto renamed = deluge::io::rename(LEGACY_MIDI_DEVICES_XML, MIDI_DEVICES_XML);
			if (renamed.has_value()) {
				// this means we moved it; confirm the migration actually landed before trusting
				// the new path.
				if (deluge::storage::bootstrap_action(StorageManager::fileExists(MIDI_DEVICES_XML))
				    == deluge::storage::Bootstrap::Load) {
					break; // fall through to parsing
				}
			}
		}
		return;
	}

	case deluge::storage::Bootstrap::UseInMemoryOnly:
		// Existence unknown: use in-memory defaults for this session and write nothing.
		return;
	}

	Error error = StorageManager::openDocumentSynchronously(MIDI_DEVICES_XML, "midiDevices");
	if (error != Error::NONE) {
		return;
	}
	parseDevices(*activeDeserializer);
	activeDeserializer->closeWriter();
	StorageManager::releaseDocumentStaging();
	successfullyReadDevicesFromFile = true;
}

void parseDevices(Deserializer& reader) {
	char const* tagName;
	while (*(tagName = reader.readNextTagOrAttributeName())) {
		if (!strcmp(tagName, "dinPorts")) {
			readDeviceFromFile(dinMIDIPorts, reader);
		}
		else if (!strcmp(tagName, "upstreamUSBDevice")) {
			readDeviceFromFile(upstreamUSBMIDICable1, reader);
		}
		else if (!strcmp(tagName, "upstreamUSBDevice2")) {
			readDeviceFromFile(upstreamUSBMIDICable2, reader);
		}
		else if (!strcmp(tagName, "upstreamUSBDevice3")) {
			readDeviceFromFile(upstreamUSBMIDICable3, reader);
		}
		else if (!strcmp(tagName, "hostedUSBDevice")) {
			readAHostedDeviceFromFile(reader);
		}

		reader.exitTag();
	}

	recountSmallestMPEZones();

	deluge::gui::ui::mpeZonesPotentiallyUpdated();
}

namespace {
/// Starts @p port from @p seed: its settings, and each zone the port has not set (as reading a zone leaves one an MCM
/// or the user set since).
void applySeed(Device& port, const deluge::midi::PortSeed& seed) {
	port.settings() = seed.settings;
	for (const auto& [direction, zones] :
	     {std::pair{deluge::midi::Direction::In, seed.in}, std::pair{deluge::midi::Direction::Out, seed.out}}) {
		const deluge::midi::MpeZones& now = port.group().zones(direction);
		const uint8_t lower = now.lower_last_member() != deluge::midi::MpeZones::kLowerOff ? now.lower_last_member()
		                                                                                   : zones.lower_last_member();
		const uint8_t upper = now.upper_last_member() != deluge::midi::MpeZones::kUpperOff ? now.upper_last_member()
		                                                                                   : zones.upper_last_member();
		(void)port.group().set_zones(direction, lower, upper);
	}
}
} // namespace

void readAHostedDeviceFromFile(Deserializer& reader) {
	std::string name;
	uint16_t vendorId = 0;
	uint16_t productId = 0;
	std::optional<uint8_t> hostPort;
	// The entry's settings go into the port it names, or (it names none: written before ports were told apart) into a
	// scratch port that then seeds every port of the device. Made at its first setting, once the identity is read.
	Device* port = nullptr;
	Endpoint* seeded = nullptr;
	std::optional<Device> scratch;

	char const* tagName;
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
		else {
			if (port == nullptr && !scratch && (!name.empty() || vendorId != 0)) {
				if (hostPort) {
					port = getOrCreateHostedPortFromDetails(&name, vendorId, productId, hostPort);
				}
				else if ((seeded = getOrCreateHostedEndpoint(&name, vendorId, productId)) != nullptr) {
					scratch.emplace(Device::hosted(*seeded, 0, midiEngine.midiThru));
				}
			}
			if (Device* into = port != nullptr ? port : (scratch ? &*scratch : nullptr)) {
				(void)readDeviceTag(*into, tagName, reader);
			}
		}
		reader.exitTag();
	}

	if (scratch && seeded != nullptr) {
		const deluge::midi::PortSeed seed{.settings = scratch->settings(),
		                                  .in = scratch->group().zones(deluge::midi::Direction::In),
		                                  .out = scratch->group().zones(deluge::midi::Direction::Out)};
		seeded->set_seed(seed);
		(void)getOrCreateHostedPort(*seeded, 0); // the device the entry describes, made as it always was
		for (Device* each : seeded->ports()) {
			if (each != nullptr) {
				applySeed(*each, seed);
			}
		}
	}
}

} // namespace MIDIDeviceManager

int ConnectedUSBMIDIDevice::sendBufferSpace() {
	// Bytes of serial MIDI, 3 per packet
	return static_cast<int>(deluge_midi_write_room(port));
}

void ConnectedUSBMIDIDevice::setup() {
	// The transport state (counters, sequence bit) is reset below the boundary,
	// from the HAL enumeration path. Default to only a single port.
	maxPortConnected = 0;
}
ConnectedUSBMIDIDevice::ConnectedUSBMIDIDevice() {
	// The real port is assigned by MIDIDeviceManager::init() before the USB stack
	// can deliver anything.
	port = 0;
	maxPortConnected = 0;
}

#pragma GCC diagnostic pop
