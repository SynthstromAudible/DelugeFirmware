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
#include "libdeluge/midi_io.h" // DelugeMidiPort
#ifdef __cplusplus
#include "definitions_cxx.hpp"
#include "io/midi/midi_device.h"
#include "midi/device.h"
#include "storage/byte_channel.h"
#include "util/containers.h"
#include <string>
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
	deluge::midi::Device* cable[4]{}; // If NULL, then no device is connected here
	ConnectedUSBMIDIDevice();
	void setup();

	// Free space in the device's send buffer, in bytes of serial MIDI.
	int sendBufferSpace();
#else
// warning - accessed as a C struct from usb driver
struct ConnectedUSBMIDIDevice {
	void* device[4];
#endif
	uint8_t maxPortConnected;

	// App policy: whether we send MIDI to this device at all (cleared for devices
	// that must not receive any, e.g. LUMI Keys). Set on (re)connection from the
	// device's name; read by the send paths.
	uint8_t canHaveMIDISent;

	// The <libdeluge/midi_io.h> port carrying this device slot's USB-MIDI byte
	// stream. Assigned once by MIDIDeviceManager::init().
	DelugeMidiPort port;
};

#ifdef __cplusplus
namespace MIDIDeviceManager {

/// Assign each ConnectedUSBMIDIDevice its boundary MIDI port and initialise the
/// MIDI transport. Must run once at startup before the USB stack is opened.
void init();

void slowRoutine();
deluge::midi::Device* readDeviceReferenceFromFile(Deserializer& reader);
/// @brief Find the hosted device a device reference names by @p name (if any) and USB ids, creating and listing it if
///        the Deluge has not seen the device before.
///
/// A known device takes the ids or name it is given.
/// @param name      Device name, or null if the reference carries none.
/// @param vendorId  USB vendor id.
/// @param productId USB product id.
/// @return The hosted device; `nullptr` if it cannot be made.
deluge::midi::Device* getOrCreateHostedMIDIDeviceFromDetails(std::string* name, uint16_t vendorId, uint16_t productId);
void readDeviceReferenceFromFlash(GlobalMIDICommand whichCommand, uint8_t const* memory);
void writeDeviceReferenceToFlash(GlobalMIDICommand whichCommand, uint8_t* memory);
void readMidiFollowDeviceReferenceFromFlash(MIDIFollowChannelType whichType, uint8_t const* memory);
void recountSmallestMPEZones();
/// @brief @p device is connected now through slot @p midiDeviceNum: its output zones are announced two routines on.
void connectedNow(deluge::midi::Device& device, int32_t midiDeviceNum);
/// @brief Counts down to announcing @p device's output zones, and announces them when it gets there.
void sendMCMsNowIfNeeded(deluge::midi::Device& device);
/// Every cable forgets the notes it holds: they were for the song that is going.
void forgetHeldNotes();

/// @brief Follow the USB peripheral's configured state: a host configuring the Deluge connects the upstream cables
///        (`configuredAsPeripheral`), and its going away disconnects them (`detachedAsPeripheral`). Only a change acts.
///        The BSP owns the USB stack and reports the state; the MIDI routine passes it on.
/// @param ip        The USB controller.
/// @param connected Whether a host has the Deluge configured now.
void notePeripheralConnected(int32_t ip, bool connected);
void writeDevicesToFile();
void readAHostedDeviceFromFile(Deserializer& reader);

/// @brief Read the device table, preferring the channel.
/// @param onDone Told how the channel operation ended, when the channel took it.
/// @return Whether the CHANNEL accepted the read -- i.e. whether @p onDone will be called.
bool readDevicesFromFile(deluge::storage::bytes::DoneFn onDone = nullptr);
void factoryReset(bool showPopup = true);

extern deluge::midi::Device upstreamUSBMIDICable1;
extern deluge::midi::Device upstreamUSBMIDICable2;
extern deluge::midi::Device upstreamUSBMIDICable3;
extern deluge::midi::Device dinMIDIPorts;

extern bool differentiatingInputsByDevice;

/// Hosted USB MIDI devices, sorted case-insensitively by name (may contain entries with empty names, which sort first)
extern deluge::fast_vector<deluge::midi::Device*> hostedMIDIDevices;

extern uint8_t lowestLastMemberChannelOfLowerZoneOnConnectedOutput;
extern uint8_t highestLastMemberChannelOfUpperZoneOnConnectedOutput;
extern bool anyChangesToSave;
} // namespace MIDIDeviceManager

#endif

/// The hosted USB-MIDI slots: the devices plugged into the Deluge, each on its own port.
extern struct ConnectedUSBMIDIDevice connectedUSBMIDIDevices[][MAX_NUM_USB_MIDI_DEVICES];
/// The computer the Deluge is plugged into, per controller: its upstream cables, on the peripheral port.
extern struct ConnectedUSBMIDIDevice peripheralConnections[];
