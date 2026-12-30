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

#include "io/midi/device_specific/specific_midi_device.h"
#include "OSLikeStuff/scheduler_api.h"
#include "gui/ui/load/load_song_ui.h"
#include "io/midi/cable_types/usb_hosted.h"
#include "io/midi/device_specific/midi_device_launch_control_xl.h"
#include "io/midi/device_specific/midi_device_lumi_keys.h"
#include "io/midi/midi_device_manager.h"
#include "memory/general_memory_allocator.h"
#include "model/song/song.h"
#include <array>
#include <new>

SpecificMidiDevice* SpecificMidiDevice::first = nullptr;

SpecificMidiDevice::SpecificMidiDevice(MIDICable& cable) : cable(cable), next(first) {
	first = this;
}

SpecificMidiDevice::~SpecificMidiDevice() {
	SpecificMidiDevice** link = &first;
	while (*link != this) {
		link = &(*link)->next;
	}
	*link = next;
}

void SpecificMidiDevice::callHook(Hook hook) {
	switch (hook) {
	case Hook::HOOK_ON_CONNECTED:
		hookOnConnected();
		break;
	case Hook::HOOK_ON_CHANGE_ROOT_NOTE:
		hookOnChangeRootNote();
		break;
	case Hook::HOOK_ON_CHANGE_SCALE:
		hookOnChangeScale();
		break;
	case Hook::HOOK_ON_ENTER_SCALE_MODE:
		hookOnEnterScaleMode();
		break;
	case Hook::HOOK_ON_EXIT_SCALE_MODE:
		hookOnExitScaleMode();
		break;
	case Hook::HOOK_ON_MIDI_LEARN:
		hookOnMIDILearn();
		break;
	case Hook::HOOK_ON_RECALCULATE_COLOUR:
		hookOnRecalculateColour();
		break;
	case Hook::HOOK_ON_TRANSITION_TO_ARRANGER_VIEW:
		hookOnTransitionToArrangerView();
		break;
	case Hook::HOOK_ON_TRANSITION_TO_CLIP_VIEW:
		hookOnTransitionToClipView();
		break;
	case Hook::HOOK_ON_TRANSITION_TO_SESSION_VIEW:
		hookOnTransitionToSessionView();
		break;
	case Hook::HOOK_ON_WRITE_HOSTED_DEVICE_TO_FILE:
		hookOnWriteHostedDeviceToFile();
		break;
	case Hook::HOOK_ON_CHANGE_TRACK_STATE:
		hookOnChangeTrackState();
		break;
	default:
		break;
	}
}

namespace {
template <typename Device>
void create(MIDICable& cable) {
	void* memory = GeneralMemoryAllocator::get().allocMaxSpeed(sizeof(Device));
	if (memory != nullptr) { // Without the memory, it's still a MIDI device like any other
		new (memory) Device(cable);
	}
}
} // namespace

void createSpecificMidiDevice(MIDICableUSBHosted& cable) {
	if (MIDIDeviceLumiKeys::matchesVendorProduct(cable.vendorId, cable.productId)) {
		create<MIDIDeviceLumiKeys>(cable);
	}
	else if (MIDIDeviceLaunchControlXL::matchesVendorProduct(cable.vendorId, cable.productId)) {
		create<MIDIDeviceLaunchControlXL>(cable);
	}
}

SpecificMidiDevice* getSpecificMidiDevice(MIDICable const& cable) {
	for (SpecificMidiDevice* device = SpecificMidiDevice::first; device != nullptr; device = device->next) {
		if (&device->cable == &cable) {
			return device;
		}
	}
	return nullptr;
}

/// @brief Space-saving function to call every specific MIDI device's hook from any entry point
/// @param hook
void iterateAndCallSpecificDeviceHook(SpecificMidiDevice::Hook hook) {
	for (SpecificMidiDevice* device = SpecificMidiDevice::first; device != nullptr; device = device->next) {
		device->callHook(hook);
	}
}

/// Ask which device is there, unless that's known already. Only called when there's something to send it, so it's never
/// asked for on a timer
static void askUpstreamForSpecificDevice() {
	// The universal identity request
	constexpr std::array<uint8_t, 6> kIdentityRequest{0xF0, 0x7E, 0x7F, 0x06, 0x01, 0xF7};
	MIDICable& cable = MIDIDeviceManager::upstreamUSBMIDICable3;
	if (cable.connectionFlags != 0 && getSpecificMidiDevice(cable) == nullptr) {
		cable.sendSysex(kIdentityRequest.data(), kIdentityRequest.size());
	}
}

/// Whether anything uses hookOnChangeTrackState(). Add to this if another device does
static bool isTrackStateUsed() {
	return MIDIDeviceLaunchControlXL::isEnabled();
}

void trackStateChanged() {
	static bool pending = false;
	if (!isTrackStateUsed() || pending) {
		return;
	}
	// Run as a task rather than now, so it sees the change once it's finished - a song load or clip creation makes
	// several in a row
	int8_t const task = addOnceTask(
	    []() {
		    pending = false;
		    // Partway through a song load, the old song's partly gone. The new one calls this again once it's in.
		    // The feature may have been turned off since this was scheduled
		    if (currentSong == nullptr || (loadSongUI.isLoadingSong() && loadSongUI.deletedPartsOfOldSong)
		        || !isTrackStateUsed()) {
			    return;
		    }
		    iterateAndCallSpecificDeviceHook(SpecificMidiDevice::Hook::HOOK_ON_CHANGE_TRACK_STATE);
		    // If one answers, this is called again
		    askUpstreamForSpecificDevice();
	    },
	    30, 0.01, "track state hook", RESOURCE_NONE);
	pending = (task >= 0);
}

bool upstreamIdentityReplyReceived(std::span<uint8_t const> sysex) {
	if (!launch_control_xl::isIdentityReply(sysex)) {
		return false;
	}
	MIDICable& cable = MIDIDeviceManager::upstreamUSBMIDICable3;
	// Not if it answered some other software's request while the feature's off, or answers twice
	if (cable.connectionFlags != 0 && getSpecificMidiDevice(cable) == nullptr
	    && MIDIDeviceLaunchControlXL::isEnabled()) {
		create<MIDIDeviceLaunchControlXL>(cable);
		if (SpecificMidiDevice* device = getSpecificMidiDevice(cable)) {
			device->hookOnConnected();
		}
	}
	return true;
}

/// This runs from the USB task, and destroys a device which hooks are called on from other tasks. That's safe only
/// because no hook yields, so this can't run partway through one, or through the list of devices
void upstreamUSBDisconnected() {
	if (SpecificMidiDevice* device = getSpecificMidiDevice(MIDIDeviceManager::upstreamUSBMIDICable3)) {
		device->~SpecificMidiDevice();
		delugeDealloc(device);
	}
}

void upstreamUSBConnected() {
	upstreamUSBDisconnected(); // Whatever was found before may be gone
	// Ask once the computer's had time to set up its MIDI. The setting's checked when this runs, as at startup it may
	// not have been read from the card yet
	addOnceTask(trackStateChanged, 30, 3, "ask upstream device", RESOURCE_NONE);
}
