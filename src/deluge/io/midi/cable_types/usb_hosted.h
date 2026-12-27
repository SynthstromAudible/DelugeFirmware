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

#include "deluge/io/midi/cable_types/usb_common.h"

class MIDICableUSBHosted : public MIDICableUSB {
public:
	virtual ~MIDICableUSBHosted() = default;
	MIDICableUSBHosted() = default;

	void writeReferenceAttributesToFile(Serializer& writer) override;
	void writeToFlash(uint8_t* memory) override;
	char const* getDisplayName() override;

	uint16_t vendorId{};
	uint16_t productId{};

	bool freshly_connected = true; // Used to trigger a specific device's hookOnConnected from the input loop

	String name;
};
