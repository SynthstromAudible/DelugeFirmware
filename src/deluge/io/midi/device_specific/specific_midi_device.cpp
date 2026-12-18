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
#include "io/midi/midi_device_manager.h"
import std.compat;
import deluge.midi.device;

SpecificMidiDeviceType getSpecificMidiDeviceType(uint16_t vendorId, uint16_t productId) {
	if (lumi_keys::matches_vendor_product(vendorId, productId)) {
		return SpecificMidiDeviceType::LUMI_KEYS;
	}

	return SpecificMidiDeviceType::NONE;
}

namespace {
void callLumiKeysHook(deluge::midi::Device& device, SpecificDeviceHook hook) {
	switch (hook) {
	case SpecificDeviceHook::HOOK_ON_CONNECTED:
		lumi_keys::on_connected(device);
		break;
	case SpecificDeviceHook::HOOK_ON_CHANGE_ROOT_NOTE:
		lumi_keys::on_change_root_note(device);
		break;
	case SpecificDeviceHook::HOOK_ON_CHANGE_SCALE:
		lumi_keys::on_change_scale(device);
		break;
	case SpecificDeviceHook::HOOK_ON_ENTER_SCALE_MODE:
		lumi_keys::on_enter_scale_mode(device);
		break;
	case SpecificDeviceHook::HOOK_ON_EXIT_SCALE_MODE:
		lumi_keys::on_exit_scale_mode(device);
		break;
	case SpecificDeviceHook::HOOK_ON_MIDI_LEARN:
		lumi_keys::on_midi_learn(device);
		break;
	case SpecificDeviceHook::HOOK_ON_RECALCULATE_COLOUR:
		lumi_keys::on_recalculate_colour(device);
		break;
	case SpecificDeviceHook::HOOK_ON_TRANSITION_TO_ARRANGER_VIEW:
		lumi_keys::on_transition_to_arranger_view(device);
		break;
	case SpecificDeviceHook::HOOK_ON_TRANSITION_TO_CLIP_VIEW:
		lumi_keys::on_transition_to_clip_view(device);
		break;
	case SpecificDeviceHook::HOOK_ON_TRANSITION_TO_SESSION_VIEW:
		lumi_keys::on_transition_to_session_view(device);
		break;
	case SpecificDeviceHook::HOOK_ON_WRITE_HOSTED_DEVICE_TO_FILE:
		lumi_keys::on_write_hosted_device_to_file(device);
		break;
	}
}
} // namespace

void callSpecificDeviceHook(deluge::midi::Device& device, SpecificDeviceHook hook) {
	// A specific device's hooks are its endpoint's: they run with its first port's device, once per endpoint
	if (device.port() != 0) {
		return;
	}
	if (getSpecificMidiDeviceType(device.vendor_id(), device.product_id()) == SpecificMidiDeviceType::LUMI_KEYS) {
		callLumiKeysHook(device, hook);
	}
}

void iterateAndCallSpecificDeviceHook(SpecificDeviceHook hook) {
	MIDIDeviceManager::forEachHostedDevice(
	    [hook](deluge::midi::Device& device) { callSpecificDeviceHook(device, hook); });
}
