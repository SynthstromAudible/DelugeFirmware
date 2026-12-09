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

// The legacy receive paths, frozen at next e5b75d33d (see legacy.h). A migration gate: retire with the differential
// once MIDI library phase 3 has shipped in a release.

#include "legacy.h"

#include "midi/message.h"

#include <array>
#include <cstddef>
#include <cstdint>

using deluge::midi::bytes_per_status;
using deluge::midi::Message;

namespace {

uint32_t fixes = 0;
std::array<uint32_t, kLegacyFixCount> counts{};

/// @brief Whether `fix` is on.
bool on(LegacyFix fix) {
	return (fixes >> fix) & 1;
}

void count(LegacyFix fix) {
	counts[fix]++;
}

/// @brief A message as delivered, its unused data bytes zeroed under fix 12.
void deliver(uint8_t cable, Message message, uint32_t stamp, LegacyCallback callback, void* context) {
	const uint8_t status = message.status_byte();
	const size_t bytes = bytes_per_status(status);
	if (on(kLegacyFix12UnusedBytes)) {
		if ((bytes < 2 && message.data1 != 0) || (bytes < 3 && message.data2 != 0)) {
			count(kLegacyFix12UnusedBytes);
		}
		if (bytes < 2) {
			message.data1 = 0;
		}
		if (bytes < 3) {
			message.data2 = 0;
		}
	}
	const LegacyEvent event{.is_sysex = 0,
	                        .cable = cable,
	                        .status = status,
	                        .data1 = message.data1,
	                        .data2 = message.data2,
	                        .stamp = stamp,
	                        .sysex = nullptr,
	                        .sysex_len = 0};
	callback(&event, context);
}

void deliver_sysex(uint8_t cable, const uint8_t* data, int32_t len, uint32_t stamp, LegacyCallback callback,
                   void* context) {
	const LegacyEvent event{.is_sysex = 1,
	                        .cable = cable,
	                        .status = 0,
	                        .data1 = 0,
	                        .data2 = 0,
	                        .stamp = stamp,
	                        .sysex = data,
	                        .sysex_len = static_cast<uint32_t>(len)};
	callback(&event, context);
}

// ---- DIN: MidiEngine::checkIncomingSerialMidi ----

bool currentlyReceivingSysExSerial = false;
uint8_t serialMidiInput[3]{};
int32_t numSerialMidiInput = 0;
uint8_t dinSysexBuffer[1024]{};
int32_t dinSysexPos = 0;

/// @brief Fix 10: F0 and F7 cancel running status and a half-received message.
void cancel_running_status() {
	if (on(kLegacyFix10RunningStatus)) {
		if (numSerialMidiInput != 0) {
			count(kLegacyFix10RunningStatus);
		}
		numSerialMidiInput = 0;
	}
}

// ---- USB: MidiEngine::checkIncomingUsbSysex, one buffer per cable ----

struct UsbSysex {
	uint8_t buffer[1024]{};
	int32_t pos = 0;
	bool corrupt = false; ///< fix 13: a byte of 0x80 or above arrived inside the payload
};
std::array<UsbSysex, 16> usbSysex{};

void check_incoming_usb_sysex(const uint8_t* msg, int32_t cableIdx, uint32_t stamp, LegacyCallback callback,
                              void* context) {
	UsbSysex& cable = usbSysex[cableIdx];

	uint8_t statusType = msg[0] & 15;
	int32_t to_read = 0;
	bool will_end = false;
	if (statusType == 0x4) {
		// sysex start or continue
		if (msg[1] == 0xf0) {
			cable.pos = 0;
			cable.corrupt = false;
		}
		to_read = 3;
	}
	else if (statusType >= 0x5 && statusType <= 0x7) {
		if (on(kLegacyFix13ShortStart) && statusType >= 0x6 && msg[1] == 0xf0) {
			if (cable.pos != 0) {
				count(kLegacyFix13ShortStart);
			}
			cable.pos = 0;
			cable.corrupt = false;
		}
		to_read = statusType - 0x4; // read between 1-3 bytes
		will_end = true;
	}

	for (int32_t i = 0; i < to_read; i++) {
		if (cable.pos >= static_cast<int32_t>(sizeof(cable.buffer))) {
			cable.pos = 0;
			return; // bail out
		}
		const uint8_t byte = msg[i + 1];
		if (on(kLegacyFix13HighBitSysex) && byte >= 0x80 && !(cable.pos == 0 && byte == 0xf0)
		    && !(will_end && i == to_read - 1 && byte == 0xf7)) {
			cable.corrupt = true;
		}
		cable.buffer[cable.pos++] = byte;
	}

	if (will_end) {
		if (cable.buffer[0] == 0xf0) {
			bool deliverable = true;
			if (on(kLegacyFix13EndWithoutF7) && cable.buffer[cable.pos - 1] != 0xf7) {
				count(kLegacyFix13EndWithoutF7);
				deliverable = false;
			}
			else if (cable.corrupt) {
				count(kLegacyFix13HighBitSysex);
				deliverable = false;
			}
			if (deliverable) {
				deliver_sysex(cableIdx, cable.buffer, cable.pos, stamp, callback, context);
			}
		}
		cable.pos = 0;
		cable.corrupt = false;
	}
}

// ---- USB: deluge::midi::decode_event ----

enum class Decoded { Message, NotAMessage, Dropped };

/// @brief decode_event, with the fixes that change what it decodes. NotAMessage is its nullopt; Dropped is a packet
///        a fix drops outright.
Decoded decode_event(const uint8_t* p, Message& message) {
	const uint8_t cin = p[0] & 0x0F;
	const uint8_t status = p[1];
	uint8_t data1 = p[2];
	uint8_t data2 = p[3];

	uint8_t type = cin;
	if (cin < 0x8) {
		if (cin == 0x2 || cin == 0x3) {
			if (on(kLegacyDecision9CinMismatch)
			    && !((cin == 0x2 && (status == 0xF1 || status == 0xF3)) || (cin == 0x3 && status == 0xF2))) {
				count(kLegacyDecision9CinMismatch);
				return Decoded::Dropped;
			}
			type = 0xF;
		}
		else if (cin == 0x5 && status >= 0xF8) {
			if (on(kLegacyDecision9Undefined) && (status == 0xF9 || status == 0xFD)) {
				count(kLegacyDecision9Undefined);
				return Decoded::Dropped;
			}
			message = Message::from_status(status, 0, 0);
			return Decoded::Message;
		}
		else if (cin == 0x5 && status == 0xF6 && on(kLegacyFix11TuneRequest)) {
			count(kLegacyFix11TuneRequest);
			usbSysex[p[0] >> 4].pos = 0;
			usbSysex[p[0] >> 4].corrupt = false;
			message = Message::from_status(status, 0, 0);
			return Decoded::Message;
		}
		else {
			return Decoded::NotAMessage;
		}
	}

	if (cin == 0xF && on(kLegacyFix13CinF)) {
		const bool carried = status == 0xF6 || status == 0xF8 || status == 0xFA || status == 0xFB || status == 0xFC
		                     || status == 0xFE || status == 0xFF;
		if (!carried) {
			count(kLegacyFix13CinF);
			return Decoded::Dropped;
		}
	}

	const auto decoded = static_cast<uint8_t>((type << 4) | (status & 0x0F));
	if (on(kLegacyFix13Padding)) {
		const size_t bytes = bytes_per_status(decoded);
		const bool padding_bad = (bytes < 2 && (data1 & 0x80) != 0) || (bytes < 3 && (data2 & 0x80) != 0);
		const bool used_bad = (bytes >= 2 && (data1 & 0x80) != 0) || (bytes >= 3 && (data2 & 0x80) != 0);
		if (padding_bad && !used_bad) {
			count(kLegacyFix13Padding);
		}
		if (bytes < 2) {
			data1 &= 0x7F;
		}
		if (bytes < 3) {
			data2 &= 0x7F;
		}
	}

	// Data bytes must be 7-bit; a set high bit signals a corrupt frame.
	if ((data1 & 0x80) != 0 || (data2 & 0x80) != 0) {
		return Decoded::NotAMessage;
	}

	message = Message::from_status(decoded, p[2], p[3]);
	return Decoded::Message;
}

} // namespace

extern "C" {

void legacy_reset(uint32_t mask) {
	fixes = mask;
	counts = {};
	currentlyReceivingSysExSerial = false;
	numSerialMidiInput = 0;
	dinSysexPos = 0;
	usbSysex = {};
}

uint32_t legacy_fix_count(uint32_t fix) {
	return fix < kLegacyFixCount ? counts[fix] : 0;
}

void legacy_din_push(uint8_t thisSerialByte, uint32_t stamp, LegacyCallback callback, void* context) {
	// If this is a status byte, then we have to store it as the first byte.
	if (thisSerialByte & 0x80) {

		switch (thisSerialByte) {

		// If it's a realtime message, we have to obey it right now, separately from any other message it was
		// inserted into the middle of
		case 0xF8 ... 0xFF:
			if (on(kLegacyDecision9Undefined) && (thisSerialByte == 0xF9 || thisSerialByte == 0xFD)) {
				count(kLegacyDecision9Undefined);
				return;
			}
			deliver(0, Message::from_status(thisSerialByte, 0, 0), stamp, callback, context);
			return;

		// Or if it's a SysEx start...
		case 0xF0:
			currentlyReceivingSysExSerial = true;
			dinSysexBuffer[0] = thisSerialByte;
			dinSysexPos = 1;
			cancel_running_status();
			return;
		}

		// If it was a Sysex stop, that's all we need to do
		if (thisSerialByte == 0xF7) {
			if (currentlyReceivingSysExSerial) {
				currentlyReceivingSysExSerial = false;
				if (dinSysexPos < static_cast<int32_t>(sizeof dinSysexBuffer)) {
					dinSysexBuffer[dinSysexPos++] = thisSerialByte;
					deliver_sysex(0, dinSysexBuffer, dinSysexPos, stamp, callback, context);
				}
			}
			cancel_running_status();
			return;
		}

		currentlyReceivingSysExSerial = false;
		numSerialMidiInput = 0;
	}

	// If not a status byte...
	else {
		// If we're currently receiving a SysEx, don't throw it away
		if (currentlyReceivingSysExSerial) {
			if (dinSysexPos < static_cast<int32_t>(sizeof dinSysexBuffer)) {
				dinSysexBuffer[dinSysexPos++] = thisSerialByte;
			}
			return;
		}

		// Ensure that we're not writing to the first byte of the buffer
		if (numSerialMidiInput == 0) {
			return;
		}
	}

	serialMidiInput[numSerialMidiInput] = thisSerialByte;
	numSerialMidiInput++;

	// If we've received the whole MIDI message, deal with it
	if (bytes_per_status(serialMidiInput[0]) == static_cast<size_t>(numSerialMidiInput)) {
		const uint8_t status = serialMidiInput[0];
		if (on(kLegacyDecision9Undefined) && (status == 0xF4 || status == 0xF5)) {
			count(kLegacyDecision9Undefined);
		}
		else {
			deliver(0, Message::from_status(status, serialMidiInput[1], serialMidiInput[2]), stamp, callback, context);
		}

		// If message was more than 1 byte long, and was a voice or mode message, then allow for running status
		if (numSerialMidiInput > 1 && ((serialMidiInput[0] & 0xF0) != 0xF0)) {
			numSerialMidiInput = 1;
		}
		else {
			numSerialMidiInput = 0;
		}
	}
}

void legacy_usb_transfer(const uint8_t* received, uint32_t bytesReceivedHere, uint32_t stamp, LegacyCallback callback,
                         void* context) {
	for (uint32_t off = 0; off + 4 <= bytesReceivedHere; off += 4) {
		const uint8_t* packet = received + off;
		Message message{};
		const Decoded decoded = decode_event(packet, message);
		if (decoded == Decoded::Dropped) {
			continue;
		}
		if (decoded == Decoded::NotAMessage) {
			// decode_event rejects SysEx fragments and corrupt frames alike. A CIN of 2/3 (system common) or >= 8
			// (voice) only fails here on a high data bit — a transmission error — so abandon the rest of the frame.
			const uint8_t cin = packet[0] & 0x0F;
			if (cin == 0x02 || cin == 0x03 || cin >= 0x08) {
				if (on(kLegacyFix5BadPacketAlone)) {
					if (off + 8 <= bytesReceivedHere) {
						count(kLegacyFix5BadPacketAlone);
					}
					continue;
				}
				break;
			}
			check_incoming_usb_sysex(packet, packet[0] >> 4, stamp, callback, context);
			continue;
		}
		deliver(packet[0] >> 4, message, stamp, callback, context);
	}
}

} // extern "C"
