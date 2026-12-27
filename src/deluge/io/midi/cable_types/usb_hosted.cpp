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

#include "usb_hosted.h"
#include "storage/storage_manager.h"

void MIDICableUSBHosted::writeReferenceAttributesToFile(Serializer& writer) {
	writer.writeAttribute("name", name.get());
	writer.writeAttributeHex("vendorId", vendorId, 4);
	writer.writeAttributeHex("productId", productId, 4);
}

void MIDICableUSBHosted::writeToFlash(uint8_t* memory) {
	*(uint16_t*)memory = vendorId;
	*(uint16_t*)(memory + 2) = productId;
}

char const* MIDICableUSBHosted::getDisplayName() {
	return name.get();
}
