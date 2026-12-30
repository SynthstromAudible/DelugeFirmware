/*
 * Copyright (c) 2023 Aria Burrell (litui)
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

#include "io/midi/midi_device.h"
#include <cstdint>
#include <span>

class MIDICableUSBHosted;

/// Something the Deluge treats specially: it responds to hooks by sending the device MIDI messages of its own. It's
/// separate from the cable it's connected by, which can be of any kind - USB either way round, or DIN.
///
/// Hooks reach every one of these there is, from when it's constructed until it's destroyed.
class SpecificMidiDevice {
public:
	explicit SpecificMidiDevice(MIDICable& cable);
	virtual ~SpecificMidiDevice();
	SpecificMidiDevice(SpecificMidiDevice const&) = delete;
	SpecificMidiDevice& operator=(SpecificMidiDevice const&) = delete;

	/// @name Hooks
	/// @{

	// Add new hooks to the below list.
	//
	// Implementations can't yield. Another task could run meanwhile and destroy the device, e.g. the USB one when it's
	// disconnected, leaving the hook and iterateAndCallSpecificDeviceHook() using freed memory.

	// Gets called once each time the device is connected.
	virtual void hookOnConnected() {};

	// Gets called when something happens that changes the root note
	virtual void hookOnChangeRootNote() {};

	// Gets called when something happens that changes the scale/mode
	virtual void hookOnChangeScale() {};

	// Gets called when entering Scale Mode in a clip
	virtual void hookOnEnterScaleMode() {};

	// Gets called when exiting Scale Mode in a clip
	virtual void hookOnExitScaleMode() {};

	// Gets called when learning/unlearning a midi device to a clip
	virtual void hookOnMIDILearn() {};

	// Gets called when recalculating colour in clip mode
	virtual void hookOnRecalculateColour() {};

	// Gets called when transitioning to ArrangerView
	virtual void hookOnTransitionToArrangerView() {};

	// Gets called when transitioning to ClipView
	virtual void hookOnTransitionToClipView() {};

	// Gets called when transitioning to SessionView
	virtual void hookOnTransitionToSessionView() {};

	// Gets called when hosted device info is saved to XML (usually after changing settings)
	virtual void hookOnWriteHostedDeviceToFile() {};

	// Gets called shortly after tracks change, or one's mute, solo or active clip does. See trackStateChanged().
	// Check the device's own community feature, as another device's may be the one that's on
	virtual void hookOnChangeTrackState() {};

	// Add an entry to this enum if adding new virtual hook functions above
	enum class Hook {
		HOOK_ON_CONNECTED = 0,
		HOOK_ON_CHANGE_ROOT_NOTE,
		HOOK_ON_CHANGE_SCALE,
		HOOK_ON_ENTER_SCALE_MODE,
		HOOK_ON_EXIT_SCALE_MODE,
		HOOK_ON_MIDI_LEARN,
		HOOK_ON_RECALCULATE_COLOUR,
		HOOK_ON_TRANSITION_TO_ARRANGER_VIEW,
		HOOK_ON_TRANSITION_TO_CLIP_VIEW,
		HOOK_ON_TRANSITION_TO_SESSION_VIEW,
		HOOK_ON_WRITE_HOSTED_DEVICE_TO_FILE,
		HOOK_ON_CHANGE_TRACK_STATE
	};

	/// @}

	// Ensure to add a case to this function when adding new hooks
	void callHook(Hook hook);

	/// What the device is connected by, though it may be unplugged at the moment
	MIDICable& cable;

private:
	friend SpecificMidiDevice* getSpecificMidiDevice(MIDICable const& cable);
	friend void iterateAndCallSpecificDeviceHook(Hook hook);

	// All of them, as a linked list
	static SpecificMidiDevice* first;
	SpecificMidiDevice* next;
};

/// Create the specific device for a hosted USB cable, if its vendor and product ID are of one
void createSpecificMidiDevice(MIDICableUSBHosted& cable);

/// The specific device connected by this cable, or null if there's none
SpecificMidiDevice* getSpecificMidiDevice(MIDICable const& cable);

void iterateAndCallSpecificDeviceHook(SpecificMidiDevice::Hook hook);

/// Call when tracks are added, removed or reordered, or one's active clip, mute or solo changes. Calls
/// hookOnChangeTrackState() shortly after, once for a whole burst of changes. Does nothing unless a community feature
/// which uses that is on
void trackStateChanged();

/// @name Devices behind a computer
/// The Deluge can't see what's connected to the computer it's plugged into, so it asks for it over SysEx on USB port 3,
/// which the user routes to the device. It does so when there's a track state to show, not on a timer. If a device
/// answers that it's one of those treated specially, it gets a specific device on port 3 until the computer's
/// disconnected.
/// @{

/// A device answered. Its reply can come in on any port, but it's port 3 which reached it.
/// Returns whether the SysEx was the reply of a device that's treated specially
bool upstreamIdentityReplyReceived(std::span<uint8_t const> sysex);
void upstreamUSBConnected();
void upstreamUSBDisconnected();

/// @}
