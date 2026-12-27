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
#include "io/midi/cable_types/usb_hosted.h"
#include "io/midi/device_specific/midi_device_launch_control_xl.h"
#include "io/midi/device_specific/midi_device_lumi_keys.h"
#include "memory/general_memory_allocator.h"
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
