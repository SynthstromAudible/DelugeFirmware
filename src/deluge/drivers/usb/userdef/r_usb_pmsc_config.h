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

// The SD card as a USB drive (usb_drive.h): a mass storage interface alongside USB MIDI. It's only there while the card
// is being shared, and there's no USB audio then, so it has audio's pipes. Endpoint numbers of its own, though

#define USB_CFG_PMSC_PIPE_IN (USB_PIPE1)
#define USB_CFG_PMSC_PIPE_OUT (USB_PIPE2)

#define USB_PMSC_EP_IN 5
#define USB_PMSC_EP_OUT 6

#define USB_PMSC_INTERFACE 1 // MIDI's is 0
