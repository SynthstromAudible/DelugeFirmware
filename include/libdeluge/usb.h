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

/// libdeluge/usb.h — the USB port's role: the computer's peripheral, or the host that MIDI devices plug into.
///
/// One role runs at a time. The application starts the port once, with the role its settings ask for, and changes the
/// role when the setting changes; the platform tears the old role down as an unplug would (a computer's USB-MIDI and
/// USB audio drop, every hosted device detaches) and brings the port up in the new one.
#ifndef LIBDELUGE_USB_H
#define LIBDELUGE_USB_H

#include "abi.h"
#include "types.h" // IWYU pragma: keep — the ABI's bool and fixed-width types, under C as well as C++
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/// @brief What the USB port is for. Stored as its value: an all-zero setting is Auto.
typedef enum DelugeUsbRole : uint8_t {
	/// Decided when the port starts or the role is chosen: a host first, and with no device connected within about two
	/// seconds, the computer's peripheral until the next start or change.
	DELUGE_USB_ROLE_AUTO = 0,
	/// The computer's peripheral: USB-MIDI and, when started with it, USB audio.
	DELUGE_USB_ROLE_COMPUTER = 1,
	/// A host: MIDI devices plug into the Deluge.
	DELUGE_USB_ROLE_DEVICES = 2,
} DelugeUsbRole;

/// Bring the USB port up in `role`. Until this is called nothing enumerates. `with_audio` decides whether the
/// peripheral's configuration carries the USB audio function as well as USB-MIDI; it holds until the next power
/// cycle, because a host reads the configuration once. Call once, after the settings that decide both are read; later
/// calls do nothing. [task]
void deluge_usb_start(bool with_audio, DelugeUsbRole role) DELUGE_NOEXCEPT;

/// Change the port's role. Before deluge_usb_start() it is recorded and, being newer, wins over the start's role;
/// after, the port switches now. Setting Computer or Devices when the port is in that role does nothing; choosing Auto
/// ends the session and decides again. [task]
void deluge_usb_set_role(DelugeUsbRole role) DELUGE_NOEXCEPT;

/// True when the port is a host (devices plug into the Deluge); false when it is the computer's peripheral, or not
/// started. [task]
bool deluge_usb_is_host(void) DELUGE_NOEXCEPT;

#ifdef DELUGE_HOST
/// Host harness only: forget the modelled role and return to the bench, where both a computer and hosted devices a
/// test attaches read as connected. Defined only by the Rust BSP's `host_app` build. [task]
void deluge_host_usb_role_reset(void) DELUGE_NOEXCEPT;
#endif

#ifdef __cplusplus
}
#endif

#endif // LIBDELUGE_USB_H
