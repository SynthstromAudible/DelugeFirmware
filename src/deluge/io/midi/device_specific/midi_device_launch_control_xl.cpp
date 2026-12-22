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

#include "io/midi/device_specific/midi_device_launch_control_xl.h"
#include "io/midi/midi_device_manager.h"
#include "io/midi/midi_follow.h"
#include "model/settings/runtime_feature_settings.h"

bool MIDIDeviceLaunchControlXL::found_upstream = false;

void MIDIDeviceLaunchControlXL::hookOnConnected() {
	midiFollow.resendTrackFeedback();
}

MIDICable* MIDIDeviceLaunchControlXL::findConnected() {
	using namespace MIDIDeviceManager;
	for (int32_t i = 0; i < hostedMIDIDevices.getNumElements(); i++) {
		auto* device = static_cast<MIDICableUSBHosted*>(hostedMIDIDevices.getElement(i));
		if (device->connectionFlags != 0 && matchesVendorProduct(device->vendorId, device->productId)) {
			return device;
		}
	}
	return found_upstream ? &upstreamUSBMIDICable3 : nullptr;
}

void MIDIDeviceLaunchControlXL::sendLEDs(MIDICable& cable, launch_control_xl::Columns const& columns) {
	for (uint8_t i = 0; i < launch_control_xl::kNumTemplates; i++) {
		launch_control_xl::LEDMessage const message = launch_control_xl::ledMessage(columns, i);
		cable.sendSysex(message.data(), message.size());
	}
}

void MIDIDeviceLaunchControlXL::searchUpstream() {
	using MIDIDeviceManager::upstreamUSBMIDICable3;
	if (found_upstream || upstreamUSBMIDICable3.connectionFlags == 0
	    || !runtimeFeatureSettings.isOn(RuntimeFeatureSettingType::LaunchControlXLFeedback)) {
		return;
	}
	constexpr uint8_t kCallsPerRequest = 20; // 2 seconds
	static uint8_t calls_until_request = 0;
	if (calls_until_request > 0) {
		calls_until_request--;
		return;
	}
	calls_until_request = kCallsPerRequest - 1;
	upstreamUSBMIDICable3.sendSysex(launch_control_xl::kIdentityRequest.data(),
	                                launch_control_xl::kIdentityRequest.size());
}

void MIDIDeviceLaunchControlXL::foundUpstream() {
	// Not if it answered some other software's request while the feature's off, or answers twice
	if (found_upstream || !runtimeFeatureSettings.isOn(RuntimeFeatureSettingType::LaunchControlXLFeedback)) {
		return;
	}
	found_upstream = true;
	midiFollow.resendTrackFeedback();
}
