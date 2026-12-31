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
#include "io/midi/midi_follow.h"
#include <algorithm>

void MIDIDeviceLaunchControlXL::hookOnConnected() {
	last_sent.reset();
	trackStateChanged();
}

void MIDIDeviceLaunchControlXL::hookOnChangeTrackState() {
	if (cable.connectionFlags == 0) {
		return;
	}
	launch_control_xl::Columns columns{}; // All unlit while the feature's off
	if (isEnabled()) {
		MidiFollow::TrackStates const tracks = midiFollow.getTrackStates();
		std::copy_n(tracks.begin(), columns.size(), columns.begin());
	}
	if (last_sent == columns) {
		return;
	}
	last_sent = columns;
	sendLEDs(columns);
}

void MIDIDeviceLaunchControlXL::sendLEDs(launch_control_xl::Columns const& columns) {
	for (uint8_t i = 0; i < launch_control_xl::kNumTemplates; i++) {
		launch_control_xl::LEDMessage const message = launch_control_xl::ledMessage(columns, i);
		cable.sendSysex(message.data(), message.size());
	}
}
