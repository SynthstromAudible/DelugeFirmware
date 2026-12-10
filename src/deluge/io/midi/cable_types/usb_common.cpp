/*
 * Copyright © 2024 Synthstrom Audible Limited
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

#include "usb_common.h"
#include "io/midi/midi_engine.h"
#include <array>
#include <span>

void MIDICableUSB::connectedNow(int32_t midiDeviceNum) {
	connectionFlags |= (1 << midiDeviceNum);
	needsToSendMCMs = 2;
}

void MIDICableUSB::sendMCMsNowIfNeeded() {
	if (needsToSendMCMs) {
		needsToSendMCMs--;
		if (!needsToSendMCMs) {
			sendAllMCMs();
		}
	}
}

bool MIDICableUSB::wantsToOutputMIDIOnChannel(deluge::midi::Message message, int32_t filter) const {
	if (message.is_system()) {
		return sendClock;
	}
	else {
		return MIDICable::wantsToOutputMIDIOnChannel(message, filter);
	}
}
