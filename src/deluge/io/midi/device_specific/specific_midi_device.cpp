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
void callLumiKeysHook(deluge::midi::Device& device, SpecificDeviceHook hook, bool colours_follow_clip) {
	switch (hook) {
	case SpecificDeviceHook::HOOK_ON_CONNECTED:
		lumi_keys::on_connected(device, colours_follow_clip);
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
		lumi_keys::on_midi_learn(device, colours_follow_clip);
		break;
	case SpecificDeviceHook::HOOK_ON_RECALCULATE_COLOUR:
		lumi_keys::on_recalculate_colour(device, colours_follow_clip);
		break;
	case SpecificDeviceHook::HOOK_ON_TRANSITION_TO_ARRANGER_VIEW:
		lumi_keys::on_transition_to_arranger_view(device, colours_follow_clip);
		break;
	case SpecificDeviceHook::HOOK_ON_TRANSITION_TO_CLIP_VIEW:
		lumi_keys::on_transition_to_clip_view(device);
		break;
	case SpecificDeviceHook::HOOK_ON_TRANSITION_TO_SESSION_VIEW:
		lumi_keys::on_transition_to_session_view(device, colours_follow_clip);
		break;
	case SpecificDeviceHook::HOOK_ON_WRITE_HOSTED_DEVICE_TO_FILE:
		lumi_keys::on_write_hosted_device_to_file(device, colours_follow_clip);
		break;
	}
}
} // namespace

namespace {
ColoursFollowClipFn g_colours_follow_clip = nullptr;
} // namespace

void setColoursFollowClip(ColoursFollowClipFn answer) {
	g_colours_follow_clip = answer;
}

bool coloursFollowClipNow() {
	return g_colours_follow_clip == nullptr || g_colours_follow_clip();
}

void callSpecificDeviceHook(deluge::midi::Device& device, SpecificDeviceHook hook, bool colours_follow_clip) {
	// A specific device's hooks are its endpoint's: they run with its first port's device, once per endpoint
	if (device.port() != 0) {
		return;
	}
	if (getSpecificMidiDeviceType(device.vendor_id(), device.product_id()) == SpecificMidiDeviceType::LUMI_KEYS) {
		callLumiKeysHook(device, hook, colours_follow_clip);
	}
}

void iterateAndCallSpecificDeviceHook(SpecificDeviceHook hook, bool colours_follow_clip) {
	MIDIDeviceManager::forEachHostedDevice([hook, colours_follow_clip](deluge::midi::Device& device) {
		callSpecificDeviceHook(device, hook, colours_follow_clip);
	});
}
