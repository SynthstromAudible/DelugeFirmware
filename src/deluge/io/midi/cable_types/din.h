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

#pragma once

#include "deluge/io/midi/midi_device.h"
#include "libdeluge/midi_io.h"

class MIDICableDINPorts final : public MIDICable {
public:
	MIDICableDINPorts() {
		connectionFlags = 1; // DIN ports are always connected
		(void)routes.add({.port = DELUGE_MIDI_DIN, .group = 0, .may_send = true});
	}

	[[nodiscard]] bool wantsToOutputMIDIOnChannel(deluge::midi::Message message, int32_t filter) const override;

	void writeReferenceAttributesToFile(Serializer& writer) override;
	void writeToFlash(uint8_t* memory) override;
	char const* getDisplayName() override;
};
