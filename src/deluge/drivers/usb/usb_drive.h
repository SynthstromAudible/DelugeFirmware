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

#pragma once

#include <stdbool.h>
#include <stdint.h>

// Shares the SD card with a computer as a (for now read-only) USB drive.
//
// A computer and the Deluge can't both use the card's filesystem at once: each keeps parts of it in memory, and neither
// would know what the other had changed. So while it's shared the Deluge does nothing else - run() doesn't return until
// it's over. To the computer, the Deluge disconnects and comes back as USB MIDI (which stays silent) and a drive, then
// does the same again to go back to normal. Outside of run(), nothing about our USB connection is any different.

#ifdef __cplusplus
extern "C" {
#endif

// Hooks for the Renesas USB peripheral driver, called from the USB task

/// The host has configured us, or it's reset us or we've been disconnected
void usbDriveConnectionChanged(void);
/// A class or vendor request, at its data stage or, if it has none, its status stage. If it's for the drive, answers it
/// and returns true
bool usbDriveClassRequest(uint16_t type, uint16_t value, uint16_t index, uint16_t length);

#ifdef __cplusplus
}

namespace deluge::usb_drive {

/// Shares the card until the computer ejects it or is unplugged, the user presses BACK or SELECT
/// (twice, if the computer's still using it), or the card's removed.
/// If it can't be shared, says why and returns straight away. Call from the UI, not while the card's in use
void run();

} // namespace deluge::usb_drive
#endif
