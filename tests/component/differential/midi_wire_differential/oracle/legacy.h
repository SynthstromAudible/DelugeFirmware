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

/// @file
/// @brief The legacy MIDI receive and send paths, frozen: the oracle of the deluge-sdk MIDI wire codecs' differential.
///
/// A copy of MidiEngine::checkIncomingSerialMidi, MidiEngine::checkIncomingUsbMidi's per-transfer loop,
/// deluge::midi::decode_event, MidiEngine::checkIncomingUsbSysex, MidiEngine::sendSerialMidi and the packing loop of
/// MIDICableUSB::sendSysex, as they stood at next e5b75d33d, cut free of MidiEngine and its globals; the parts of
/// src/midi they call are frozen beside them (legacy_midi.h). Every decision is
/// the legacy code's own, in its order.
///
/// Each fix the wire crate makes (docs/superpowers/specs/2026-12-09-midi-wire-crate-design.md) is a switch at the
/// legacy decision it changes, off by default, and counts each time it changes what the legacy code would have done.
///
/// A migration gate: retired, with the differential, once MIDI library phase 3 has shipped in a release.

#include <cstdint>

extern "C" {

/// @brief The listed fixes, as bits of legacy_reset's mask.
enum LegacyFix : uint32_t {
	kLegacyFix5BadPacketAlone = 0, ///< a corrupt USB packet drops itself, not the rest of its transfer
	kLegacyDecision9Undefined,     ///< F4, F5, F9 and FD are dropped
	kLegacyDecision9CinMismatch,   ///< code index 0x2/0x3 need their matching system-common status
	kLegacyFix10RunningStatus,     ///< F0 and F7 cancel running status and a half-received message
	kLegacyFix11TuneRequest,       ///< a code index 0x5 F6 is a tune request, and aborts a SysEx in progress
	kLegacyFix12UnusedBytes,       ///< unused data bytes are 0
	kLegacyFix13HighBitSysex,      ///< a USB SysEx holding a byte of 0x80 or above is dropped
	kLegacyFix13EndWithoutF7,      ///< a USB SysEx whose end packet doesn't end in F7 is dropped
	kLegacyFix13ShortStart,        ///< F0 starting a code index 0x6/0x7 packet starts a new SysEx
	kLegacyFix13CinF,              ///< code index 0xF carries only F6 and the defined real-time bytes
	kLegacyFix13Padding,           ///< a USB packet's unused bytes are never checked for the high bit
	kLegacyFixCount,
};

/// @brief A message or a whole SysEx the legacy code delivered.
struct LegacyEvent {
	uint8_t is_sysex;
	uint8_t cable;
	uint8_t status; ///< the status byte: the kind ORed with the channel for a voice kind
	uint8_t data1;
	uint8_t data2;
	uint32_t stamp;
	const uint8_t* sysex; ///< the SysEx, F0 and F7 included, valid during the callback
	uint32_t sysex_len;
};

typedef void (*LegacyCallback)(const LegacyEvent* event, void* context);

/// @brief Forgets every receive state and count, and switches on the fixes in `fixes` (bit n: LegacyFix n).
void legacy_reset(uint32_t fixes);

/// @brief How often `fix` changed the legacy outcome since the last reset.
uint32_t legacy_fix_count(uint32_t fix);

/// @brief One DIN byte, as checkIncomingSerialMidi took it, arriving at `stamp`.
void legacy_din_push(uint8_t byte, uint32_t stamp, LegacyCallback callback, void* context);

/// @brief One USB transfer of `len` bytes, as checkIncomingUsbMidi took it, arriving at `stamp`. Every cable is one
///        the device has: the legacy fallback of an unknown cable to cable 0 is routing, left to phase 3.
void legacy_usb_transfer(const uint8_t* packets, uint32_t len, uint32_t stamp, LegacyCallback callback, void* context);

/// @brief The DIN bytes sendSerialMidi wrote for a message; returns how many.
uint32_t legacy_din_send(uint8_t status, uint8_t data1, uint8_t data2, uint8_t* out);

/// @brief The event packets MIDICableUSB::sendSysex's packing loop gives a SysEx (F0…F7) on `cable`, without the
///        app's length check or its 0x7D reply rewrite; returns how many. Each packet is its four bytes in wire
///        order, as a big-endian word.
uint32_t legacy_sysex_usb_pack(const uint8_t* message, uint32_t len, uint8_t cable, uint32_t* out);

/// @brief deluge::midi::pack_event's packet for a message, as a big-endian word of its wire bytes.
uint32_t legacy_pack_event(uint8_t status, uint8_t data1, uint8_t data2, uint8_t cable);
}
