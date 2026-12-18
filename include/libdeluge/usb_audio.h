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

/// libdeluge/usb_audio.h — USB audio as a peripheral (the port and its role: `usb.h`).
///
/// The device presents USB-MIDI and, when started with audio, a USB Audio Class 2.0 function: a stereo stream
/// from the host (its speaker) and one to it (its microphone), both 44.1 kHz. Our sample clock sets the rate: the
/// stream to the host carries as many frames as the codec has played since its last packet, and is the implicit
/// feedback for the stream from the host, so a host that honours it sends exactly as fast as we play. The platform
/// owns the USB side of both streams and matches the two clocks; the application sees them as the USB port of each
/// render block (`audio_ports.h`), in step with the codec's.
#ifndef LIBDELUGE_USB_AUDIO_H
#define LIBDELUGE_USB_AUDIO_H

#include "abi.h"
#include "types.h" // IWYU pragma: keep — the ABI's bool and fixed-width types, under C as well as C++

#ifdef __cplusplus
extern "C" {
#endif

/// Whether the port was started with the USB audio function (`deluge_usb_start`). [task] [audio]
bool deluge_usb_audio_present(void) DELUGE_NOEXCEPT;

#ifdef __cplusplus
}
#endif

#endif // LIBDELUGE_USB_AUDIO_H
