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
#include "types.h" // IWYU pragma: keep — the ABI's bool and fixed-width types, under C as well as C++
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

/// The USB-MIDI ports a computer sees when the Deluge is its USB device: port 1 "Deluge MIDI" on cable 0, port 2
/// "Deluge MPE" on cable 1, port 3 "Deluge SysEx" on cable 2 (for tools: the app takes only SysEx from it and sends it
/// only replies). The board's USB descriptor declares exactly this many, one per app upstream cable.
#define DELUGE_USB_MIDI_DEVICE_PORTS 3

/// The hosted USB-MIDI device slots the board keeps, each its own port after the computer's: deluge_midi_usb_host_port
/// (0 .. this - 1). The app follows exactly this many.
#define DELUGE_USB_HOST_MIDI_SLOTS 6

/// Initialise the MIDI transport: zero the USB-MIDI transport state and prepare
/// its transfer descriptors. Call once at startup, before the USB stack is
/// opened (DIN needs no init beyond the UART the board already brings up). A
/// BSP whose USB stack owns its own lifecycle may make this a no-op. [task]
void deluge_midi_init(void) DELUGE_NOEXCEPT;

/// Number of MIDI ports the board exposes. [task] [audio]
uint8_t deluge_midi_port_count(void) DELUGE_NOEXCEPT;

/// The port carrying the USB peripheral connection: the computer the Deluge is plugged into. Stable for the life of
/// the boot. Its virtual cables are addressed inside the 4-byte event packets, not by separate ports. [task]
DelugeMidiPort deluge_midi_usb_peripheral_port(void) DELUGE_NOEXCEPT;

/// The port carrying hosted USB-MIDI slot `slot` (0-based, below MAX_NUM_USB_MIDI_DEVICES): the device plugged into
/// the Deluge there, if any. Never the peripheral's port. Stable for the life of the boot. [task]
DelugeMidiPort deluge_midi_usb_host_port(uint8_t slot) DELUGE_NOEXCEPT;

/// The most virtual cables one hosted device's endpoint carries (a USB-MIDI 1.0 cable number is 4 bits).
#define DELUGE_USB_MAX_CABLES 16
/// Bytes of a hosted device's name, its NUL included.
#define DELUGE_USB_NAME_BYTES 33
/// Bytes of a hosted device's cable name, its NUL included.
#define DELUGE_USB_CABLE_NAME_BYTES 17

/// What is on a MIDI port, as the board finds it: DIN, the computer the Deluge is plugged into, or the device in a
/// hosted USB-MIDI slot.
typedef struct DelugeMidiEndpoint {
	/// Changes whenever the port's connection changes (a computer connecting again, another device in a slot), even
	/// to an identical one; never 0. DIN's is always 1.
	uint32_t generation;
	/// A hosted device's USB IDs; 0 for DIN and the computer.
	uint16_t vendor_id;
	uint16_t product_id;
	/// Cables the far end sends on, and cables it receives on (each at most DELUGE_USB_MAX_CABLES; 0 when it has no
	/// endpoint that way). DIN has one each way; the computer has DELUGE_USB_MIDI_DEVICE_PORTS each way.
	uint8_t cables_from_device;
	uint8_t cables_to_device;
	/// The transport (a DelugeMidiPortKind).
	uint8_t kind;
	/// A hosted device's product string, else its manufacturer's, else empty; empty for DIN and the computer (which
	/// names nothing to a device). NUL-terminated UTF-8.
	char name[DELUGE_USB_NAME_BYTES];
	/// Each cable's name, else empty: a hosted device's jack names; the computer's are the Deluge's own port names.
	/// NUL-terminated UTF-8.
	char cable_names[DELUGE_USB_MAX_CABLES][DELUGE_USB_CABLE_NAME_BYTES];
} DelugeMidiEndpoint;

/// What is on `port`, if anything: true with `*out` filled, else false (`*out` untouched). DIN is always there; the
/// computer is there while it has configured the Deluge as its USB device; a hosted slot while a device is plugged in.
/// Any other port past the last hosted slot reads false (deluge_midi_port_count() may count fewer: the host build
/// counts none while nothing is attached, yet DIN reads present). Level state: the app compares `generation` with what
/// it last saw to learn the port's connection changed, however often it changed between looks. [task]
bool deluge_midi_endpoint(DelugeMidiPort port, DelugeMidiEndpoint* out) DELUGE_NOEXCEPT;

/// The app has connected `generation` on `port` (0: nothing; DIN ignores it). From then on the board serves a USB
/// port's reads, writes and write room only while what is on it is that connection: a write made for a connection
/// that has since gone (a computer replugged, a device swapped, before the app has looked) is refused, its input is
/// held until accepted, and accepting a new connection first drops what was queued or half-sent for any other, and
/// any input the old one left unread. Call after connecting, and with 0 after disconnecting. [task]
void deluge_midi_endpoint_accept(DelugeMidiPort port, uint32_t generation) DELUGE_NOEXCEPT;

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
/// count; USB reads every waiting packet whose packets fit, and one USB-MIDI packet can complete two UMP packets, so a
/// USB read needs `max` of at least 2 (below that it reads nothing). A hosted slot's packets are stamped when the
/// board takes them from its USB host stack, which it does as the app reads: their stamps are at the app's read rate,
/// not their arrival's. Ports with nothing connected read 0. [task]
uint32_t deluge_midi_read_ump(DelugeMidiPort port, DelugeMidiUmp* dst, uint32_t max) DELUGE_NOEXCEPT;

/// Service the MIDI transport: pump all MIDI transport state machines,
/// non-blocking — USB send/receive arming, enumeration polling, draining
/// hardware completion events. The application calls this from its MIDI
/// routine; it is the pull point that replaces the USB stack calling up into
/// the app. (DIN has no state machine; a BSP whose executor already drives the
/// USB task may make this a no-op.) [task]
void deluge_midi_service(void) DELUGE_NOEXCEPT;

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

/// Host harness only: plug a device into hosted slot `slot` with the details at `endpoint` (its generation is ignored:
/// the slot's next one is assigned), replacing any device there. Its port then reads the packets queued with
/// deluge_host_usb_endpoint_in() and keeps what the app sends for deluge_host_usb_endpoint_out_take(). [task]
void deluge_host_usb_endpoint_attach(uint8_t slot, const DelugeMidiEndpoint* endpoint) DELUGE_NOEXCEPT;

/// Host harness only: unplug hosted slot `slot`'s device, emptying its queued input and kept output. [task]
void deluge_host_usb_endpoint_detach(uint8_t slot) DELUGE_NOEXCEPT;

/// Host harness only: queue `count` 4-byte USB-MIDI 1.0 event packets from hosted slot `slot`'s device as one
/// transfer. Ignored for an empty slot. [task]
void deluge_host_usb_endpoint_in(uint8_t slot, const uint8_t* packets, uint32_t count) DELUGE_NOEXCEPT;

/// Host harness only: move up to `cap` bytes (whole packets) of what the app sent to hosted slot `slot`'s device into
/// `dst`, oldest first; returns how many. [task]
uint32_t deluge_host_usb_endpoint_out_take(uint8_t slot, uint8_t* dst, uint32_t cap) DELUGE_NOEXCEPT;

/// Host harness only: queue `count` 4-byte USB-MIDI 1.0 event packets as one transfer on the attached connection.
/// [task]
void deluge_host_usb_midi_in(const uint8_t* packets, uint32_t count) DELUGE_NOEXCEPT;

/// Host harness only: move up to `cap` bytes (whole packets) of what the app sent on the attached connection into
/// `dst`, oldest first; returns how many. [task]
uint32_t deluge_host_usb_midi_out_take(uint8_t* dst, uint32_t cap) DELUGE_NOEXCEPT;

/// Host harness only: stall (true) or release (false) `port`'s output (0 DIN, 1 the USB peripheral). While stalled
/// nothing leaves the port's queue, so it fills as it would behind a slow wire. [task]
void deluge_host_midi_out_stall(DelugeMidiPort port, bool stalled) DELUGE_NOEXCEPT;
#endif

#ifdef __cplusplus
}
#endif

#endif // LIBDELUGE_MIDI_IO_H
