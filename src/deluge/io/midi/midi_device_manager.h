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

#pragma once
#include "board_config.h"
#include "libdeluge/midi_io.h" // DelugeMidiPort
import std.compat;
import deluge.midi.device;
import deluge.midi.protocol;
#ifdef __cplusplus
#include "base/notify/outcome.h"
#include "definitions_cxx.hpp"
#include "io/midi/midi_device.h"

#include "util/containers.h"
class Serializer;
class Deserializer;

#else
#include "definitions.h"

#endif

#ifdef __cplusplus
/* A ConnectedUSBMIDIDevice is the app-side, purely logical record of one USB-MIDI
 * device slot: which cables hang off it, whether we may send to it, and the
 * <libdeluge/midi_io.h> port that carries its traffic. The USB transport
 * itself (buffers, transfer descriptors, send/receive state machine, connection
 * tracking) lives below the boundary in the BSP: input arrives on the device's
 * port as UMP packets (deluge_midi_read_ump), and output is written to it as UMP
 * packets (deluge_midi_write_ump), the board encoding them as it queues them.
 */
class ConnectedUSBMIDIDevice {
public:
	/// The live link on this slot: its boundary port (assigned once by MIDIDeviceManager::init()) and, while something
	/// is connected, each cable's device and live group (a hosted slot's made on connect; the computer's static).
	deluge::midi::Connection connection;

	// Free space in the device's send buffer, in bytes of serial MIDI.
	int sendBufferSpace();
};
#endif

#ifdef __cplusplus
namespace MIDIDeviceManager {

/// Assign each ConnectedUSBMIDIDevice its boundary MIDI port and initialise the
/// MIDI transport. Must run once at startup before the USB stack is opened.
void init();

void slowRoutine();
/// A device a file or flash names, and whether the name means any port of its endpoint (a hosted one saved without a
/// port).
struct DeviceRef {
	deluge::midi::Device* device = nullptr;
	bool any_port = false;
};
/// The device a `<device>` reference names (made if the Deluge has not seen it); none if it names none or out of RAM.
DeviceRef readDeviceReferenceFromFile(Deserializer& reader);
/// Port @p host_port (numbered from 1; none: port 1) of the endpoint @p name / @p vendorId / @p productId names, both
/// made if none. A port named marks the endpoint several-port. Null when out of RAM.
deluge::midi::Device* getOrCreateHostedPortFromDetails(std::string* name, uint16_t vendorId, uint16_t productId,
                                                       std::optional<uint8_t> host_port);
/// The port number (from 1) a reference to @p device saves: for a port of a several-port endpoint, unless the
/// reference means @p any_port; else none.
std::optional<uint8_t> savedHostPort(const deluge::midi::Device& device, bool any_port);
/// Port @p port (0-based) of the endpoint @p name / @p vendorId / @p productId names, both made and listed if the
/// Deluge has not seen them (see getOrCreateHostedEndpoint: a known endpoint takes the name and ids given). Null when
/// out of RAM.
deluge::midi::Device* getOrCreateHostedMIDIDeviceFromDetails(std::string* name, uint16_t vendorId, uint16_t productId,
                                                             uint8_t port = 0);
void readDeviceReferenceFromFlash(GlobalMIDICommand whichCommand, uint8_t const* memory);
void writeDeviceReferenceToFlash(GlobalMIDICommand whichCommand, uint8_t* memory);
void readMidiFollowDeviceReferenceFromFlash(MIDIFollowChannelType whichType, uint8_t const* memory);
void recountSmallestMPEZones();
/// @brief Tell the UI what the USB host stack did, once USB has finished booting: the boot's own attaches show nothing.
/// @param event What happened on the host port.
void raiseUsbHost(deluge::base::notify::UsbHostEvent event);
/// @brief @p device is connected now through slot @p midiDeviceNum: its output zones are announced two routines on.
void connectedNow(deluge::midi::Device& device, int32_t midiDeviceNum);
/// @brief Counts down to announcing @p device's output zones, and announces them when it gets there.
void sendMCMsNowIfNeeded(deluge::midi::Device& device);
/// Every cable forgets the notes it holds: they were for the song that is going.
void forgetHeldNotes();

/// @brief A computer configured the Deluge as its USB device: the upstream cables connect on controller @p ip's
///        peripheral connection. Called by the USB endpoint handler for each new connection.
void configuredAsPeripheral(int32_t ip);
/// @brief The computer went: the upstream cables disconnect from controller @p ip's peripheral connection.
void detachedAsPeripheral(int32_t ip);

extern deluge::midi::Device upstreamUSBMIDICable1;
extern deluge::midi::Device upstreamUSBMIDICable2;
extern deluge::midi::Device upstreamUSBMIDICable3;
extern deluge::midi::Device dinMIDIPorts;

/// The computer's connection: its ports are upstreamUSBMIDICable1, 2 and 3 (cables 0 to 2), the third for tools only
/// (SysEx in, replies out).
extern deluge::midi::Endpoint computerEndpoint;
/// DIN's endpoint: the DIN sockets, one port (dinMIDIPorts).
extern deluge::midi::Endpoint dinEndpoint;
/// DIN's live link: attached once, at init, and never detached.
extern deluge::midi::Connection dinConnection;

/// DIN's live group.
[[nodiscard]] deluge::midi::GroupProtocol& dinGroup();
/// The live group of the computer's port @p port on USB controller @p controller: it outlives the computer going.
[[nodiscard]] deluge::midi::GroupProtocol& computerGroup(int32_t controller, deluge::midi::UpstreamPort port);
/// The live group @p route reaches on @p device's connections, or null where none is connected.
[[nodiscard]] deluge::midi::GroupProtocol* groupOn(const deluge::midi::Device& device, deluge::midi::Route route);
/// Sets @p device's @p direction zones, in its configuration (what is saved) and in every live group it has (DIN's, the
/// computer's, each plugged-in unit's connection): the one path a menu edit and the settings applied both take. Held
/// notes stay; announcing an output change to the device is the caller's.
void setPortZones(deluge::midi::Device& device, deluge::midi::Direction direction, uint8_t lower_last,
                  uint8_t upper_last);

/// Calls @p f with each of the computer's port devices, by cable.
void forEachComputerPort(std::invocable<deluge::midi::Device&> auto&& f) {
	for (deluge::midi::Device* device : computerEndpoint.ports()) {
		if (device != nullptr) {
			f(*device);
		}
	}
}

extern bool differentiatingInputsByDevice;

/// Hosted USB-MIDI endpoints, sorted case-insensitively by name (entries with empty names sort first); each holds its
/// port devices.
extern deluge::fast_vector<deluge::midi::Endpoint*> hostedEndpoints;

/// Calls @p f with every hosted port device: endpoints in order, each one's ports by index.
void forEachHostedDevice(std::invocable<deluge::midi::Device&> auto&& f) {
	for (deluge::midi::Endpoint* endpoint : hostedEndpoints) {
		for (deluge::midi::Device* device : endpoint->ports()) {
			if (device != nullptr) {
				f(*device);
			}
		}
	}
}

/// Calls @p f with each live group of @p device: DIN's, the computer's port's on each controller (connected or not), or
/// each connected unit's for a hosted port.
void forEachConnectedGroup(deluge::midi::Device& device, std::invocable<deluge::midi::GroupProtocol&> auto&& f);

/// The endpoint with @p name (else, without one or unmatched, @p vendorId / @p productId), made if none: as a song
/// or the USB stack names it. A found one takes the name and ids given. Null when out of RAM.
deluge::midi::Endpoint* getOrCreateHostedEndpoint(std::string* name, uint16_t vendorId, uint16_t productId);
/// Port @p port of @p endpoint, made if none. Null when out of RAM or past the ports an endpoint can have.
deluge::midi::Device* getOrCreateHostedPort(deluge::midi::Endpoint& endpoint, uint8_t port);

extern uint8_t lowestLastMemberChannelOfLowerZoneOnConnectedOutput;
extern uint8_t highestLastMemberChannelOfUpperZoneOnConnectedOutput;
} // namespace MIDIDeviceManager

#endif

/// The hosted USB-MIDI slots: the devices plugged into the Deluge, each on its own port.
extern struct ConnectedUSBMIDIDevice connectedUSBMIDIDevices[DELUGE_USB_NUM_CONTROLLERS][MAX_NUM_USB_MIDI_DEVICES];
/// The computer the Deluge is plugged into, per controller: its upstream cables, on the peripheral port.
extern struct ConnectedUSBMIDIDevice peripheralConnections[];

#ifdef __cplusplus
namespace MIDIDeviceManager {
void forEachConnectedGroup(deluge::midi::Device& device, std::invocable<deluge::midi::GroupProtocol&> auto&& f) {
	switch (device.kind()) {
	case deluge::midi::DeviceKind::Din:
		f(dinGroup());
		return;
	case deluge::midi::DeviceKind::UsbUpstream:
		for (int32_t controller = 0; controller < DELUGE_USB_NUM_CONTROLLERS; controller++) {
			f(computerGroup(controller, device.upstream_port()));
		}
		return;
	case deluge::midi::DeviceKind::UsbDownstream:
		for (auto& controller : connectedUSBMIDIDevices) {
			for (ConnectedUSBMIDIDevice& slot : controller) {
				for (uint8_t cable = 0; cable < slot.connection.cable_count(); cable++) {
					const deluge::midi::Connection::Cable* found = slot.connection.cable(cable);
					if (found != nullptr && found->device == &device && found->group != nullptr) {
						f(*found->group);
					}
				}
			}
		}
		return;
	}
}
} // namespace MIDIDeviceManager
#endif
