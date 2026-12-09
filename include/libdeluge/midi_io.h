/*
 * Copyright © 2014-2025 Synthstrom Audible Limited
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

/// libdeluge/midi_io.h — raw MIDI byte streams.
///
/// Transport-agnostic: a "port" may be a DIN UART or a USB-MIDI virtual cable.
/// The boundary moves raw bytes; MIDI parsing stays in the application. This
/// header reads input and reports the ports; output goes through
/// `libdeluge/timed_output.h`. Backed by `deluge-bsp::uart` and `::usb`.
#ifndef LIBDELUGE_MIDI_IO_H
#define LIBDELUGE_MIDI_IO_H

#include "abi.h"
#include "types.h"
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/// Opaque MIDI port id, 0 .. deluge_midi_port_count()-1.
typedef uint8_t DelugeMidiPort;

/// @brief Kind of MIDI transport behind a port.
typedef enum DelugeMidiPortKind : uint8_t {
	DELUGE_MIDI_DIN = 0,
	DELUGE_MIDI_USB_DEVICE = 1,
	DELUGE_MIDI_USB_HOST = 2,
} DelugeMidiPortKind;

/// Number of independent USB controllers (IP cores) the board has, each hosting
/// its own table of USB-MIDI devices. The application dimensions its
/// per-controller device arrays by this. Mirrors the RZ/A1L HAL's USB_NUM_USBIP
/// (=1); declared here so app code can size those arrays without including the
/// USB HAL.
#define DELUGE_USB_NUM_CONTROLLERS 1

/// Initialise the MIDI transport: zero the USB-MIDI transport state and prepare
/// its transfer descriptors. Call once at startup, before the USB stack is
/// opened (DIN needs no init beyond the UART the board already brings up). A
/// BSP whose USB stack owns its own lifecycle may make this a no-op. [task]
void deluge_midi_init(void) DELUGE_NOEXCEPT;

/// Number of MIDI ports the board exposes. [task] [audio]
uint8_t deluge_midi_port_count(void) DELUGE_NOEXCEPT;

/// The port carrying USB-MIDI device slot `device` (0-based) on `controller`.
/// Stable for the life of the boot. One port per USB-MIDI device: the device's
/// virtual cables are addressed inside the 4-byte event packets that flow over
/// the port, not by separate ports. [task]
DelugeMidiPort deluge_midi_usb_port(uint8_t controller, uint8_t device) DELUGE_NOEXCEPT;

/// A received UMP packet and its arrival stamp.
typedef struct DelugeMidiUmp {
	/// A whole UMP packet (type 0x1 system, 0x2 MIDI 1.0 voice or 0x3 SysEx7); unused words are 0. The group is the
	/// USB-MIDI cable number; DIN is group 0.
	uint32_t words[4];
	/// The capture stamp of the input that completed it (see `deluge_audio_stamp_to_render_offset`).
	uint32_t stamp;
} DelugeMidiUmp;

/// Read up to `max` received packets from `port` into `dst`; returns how many. Non-blocking. The BSP decodes the
/// port's bytes or USB-MIDI 1.0 packets as it reads: DIN reads at most 12 bytes per call, the app's per-routine
/// count; USB reads every waiting packet that fits. Ports with nothing connected read 0. [task]
uint32_t deluge_midi_read_ump(DelugeMidiPort port, DelugeMidiUmp* dst, uint32_t max) DELUGE_NOEXCEPT;

/// Read up to `max` received bytes from `port` into `dst`, filling `*arrival_ticks` with the capture
/// stamp of the drained batch's arrival (see `deluge_audio_stamp_to_render_offset`), as
/// deluge_midi_din_read_timed() does per byte. Every message in the batch shares that one stamp.
/// Non-blocking; returns the number of bytes copied (0 if none available). USB-MIDI ports deliver
/// whole 4-byte USB-MIDI 1.0 event packets exactly as received — every Code Index Number, SysEx
/// included, cable number in the header's high nibble — so the count is a multiple of 4 and a packet
/// is never split (with `max` < 4 nothing is read). Decode them with the deluge_midi protocol
/// library. The BSP arms its own receive transfers — there is nothing to re-arm or poll at this
/// boundary. [task]
uint32_t deluge_midi_read_timed(DelugeMidiPort port, uint8_t* dst, uint32_t max,
                                uint32_t* arrival_ticks) DELUGE_NOEXCEPT;

/// Read the next received DIN/serial MIDI byte together with its capture stamp.
/// Returns true and fills `*byte` and `*arrival_stamp` when a byte was
/// available; false (leaving the outputs untouched) when the RX buffer is
/// empty. `*arrival_stamp` is the event's capture stamp; see
/// `deluge_audio_stamp_to_render_offset`. Non-blocking. [task]
bool deluge_midi_din_read_timed(uint8_t* byte, uint32_t* arrival_stamp) DELUGE_NOEXCEPT;

/// Service the MIDI transport: pump all MIDI transport state machines,
/// non-blocking — USB send/receive arming, enumeration polling, draining
/// hardware completion events. The application calls this from its MIDI
/// routine; it is the pull point that replaces the USB stack calling up into
/// the app. (DIN has no state machine; a BSP whose executor already drives the
/// USB task may make this a no-op.) [task]
void deluge_midi_service(void) DELUGE_NOEXCEPT;

/// USB-MIDI role queries. On this board USB host is the MIDI-device transport, so
/// the app reads its role through the MIDI boundary rather than the USB-stack mode
/// globals.
///
/// True when the USB controller acts as a host (devices plug into the Deluge);
/// false when it is a peripheral (the Deluge plugs into a computer). The app uses
/// this to decide how many USB-MIDI devices it may enumerate per controller. [task]
bool deluge_midi_usb_is_host(void) DELUGE_NOEXCEPT;

/// True when, as a USB peripheral, a host is attached (has enumerated us).
/// Meaningless in host mode. [task]
bool deluge_midi_usb_peripheral_connected(void) DELUGE_NOEXCEPT;

/// @brief A USB-host enumeration event observed since the last poll.
///
/// USB host is the MIDI-device transport on this board, so these surface through the MIDI
/// boundary.
typedef enum DelugeUsbHostEvent : uint8_t {
	DELUGE_USB_HOST_NONE = 0,
	DELUGE_USB_HOST_HUB_ATTACHED,
	DELUGE_USB_HOST_DEVICE_DETACHED,
	DELUGE_USB_HOST_DEVICE_NOT_RECOGNIZED,
	DELUGE_USB_HOST_DEVICES_MAX,
} DelugeUsbHostEvent;

/// Drain the next pending USB-host enumeration event (NONE if none pending).
///
/// Pull-based, not a callback: the USB host stack records events and the app
/// polls for them, then decides what to display and localize. The USB stack
/// does no UI/localization and never calls up into the app. [task]
DelugeUsbHostEvent deluge_midi_poll_usb_host_event(void) DELUGE_NOEXCEPT;

#ifdef DELUGE_HOST
/// Host harness only: attach (true) or detach (false) a USB-MIDI peripheral connection. Detached, the default, the
/// host has no USB-MIDI, as before; attached, port 1 reads as connected, takes the packets queued with
/// deluge_host_usb_midi_in() and keeps what the app sends for deluge_host_usb_midi_out_take(). Either way the queued
/// input and kept output are emptied. Defined only by the Rust BSP's `host_app` build. [task]
void deluge_host_usb_midi_attach(bool attached) DELUGE_NOEXCEPT;

/// Host harness only: queue `count` 4-byte USB-MIDI 1.0 event packets as one transfer on the attached connection.
/// [task]
void deluge_host_usb_midi_in(const uint8_t* packets, uint32_t count) DELUGE_NOEXCEPT;

/// Host harness only: move up to `cap` bytes (whole packets) of what the app sent on the attached connection into
/// `dst`, oldest first; returns how many. [task]
uint32_t deluge_host_usb_midi_out_take(uint8_t* dst, uint32_t cap) DELUGE_NOEXCEPT;
#endif

#ifdef __cplusplus
}
#endif

#endif // LIBDELUGE_MIDI_IO_H
