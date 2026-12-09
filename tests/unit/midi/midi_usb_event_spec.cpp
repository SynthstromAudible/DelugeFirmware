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

#include "legacy_oracle.h"
#include "midi/message.h"
#include "midi/usb_event.h"
#include "support/printers/midi_message_printer.h"
#include <array>
#include <cppspec.hpp>
#include <cstdint>
#include <optional>
#include <vector>

using namespace deluge::midi;

namespace {

// Packing and decoding happen at compile time when their inputs are known, and inline on the send and receive paths.
static_assert(pack_event(Message::note_on(5, 60, 100), 1).word() == 0x643C9519u);
static_assert(decode_event(UsbEventPacket{.header = 0x19, .status = 0x95, .data1 = 60, .data2 = 100})->message
              == Message::note_on(5, 60, 100));

/// @brief Every message the firmware's factories build, every status byte with data, and note-ons on every channel
///        and two out of range.
std::vector<Message> every_message() {
	std::vector<Message> all{
	    Message::note_on(5, 60, 100),
	    Message::note_off(5, 60, 64),
	    Message::poly_aftertouch(1, 60, 9),
	    Message::control_change(9, 74, 32),
	    Message::program_change(1, 5),
	    Message::channel_aftertouch(2, 7),
	    Message::pitch_bend(3, 0x2001),
	    Message::clock(),
	    Message::start(),
	    Message::continue_playback(),
	    Message::stop(),
	    Message::song_position(1000),
	};
	for (int s = 0x80; s <= 0xFF; s++) {
		all.push_back(Message::from_status(static_cast<uint8_t>(s), 0x12, 0x34));
	}
	for (const uint8_t channel : {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 17, 32}) {
		all.push_back(Message::note_on(channel, 60, 100));
	}
	return all;
}

/// @brief What the new decoder gives, in the legacy decoder's five bytes.
std::optional<std::array<uint8_t, 5>> decoded_fields(UsbEventPacket packet) {
	const std::optional<DecodedEvent> event = decode_event(packet);
	if (!event) {
		return std::nullopt;
	}
	const std::array<uint8_t, 4> f = legacy_oracle::fields(event->message);
	return std::array<uint8_t, 5>{event->cable, f[0], f[1], f[2], f[3]};
}

} // namespace

// clang-format off
describe midi_usb_event("deluge::midi USB-MIDI event packets", $ {
	context("pack_event", _ {
		it("packs a note-on onto cable 0", _ {
			UsbEventPacket p = pack_event(Message::note_on(0, 60, 100));
			expect(p.header).to_equal(0x09); // cable 0, code index number 9 (note-on)
			expect(p.status).to_equal(0x90); // note-on, channel 0
			expect(p.data1).to_equal(60);
			expect(p.data2).to_equal(100);
		});

		it("encodes the virtual cable in the header's high nibble", _ {
			UsbEventPacket p = pack_event(Message::control_change(1, 7, 64), 2);
			expect(p.cable()).to_equal(2);
			expect(p.code_index_number()).to_equal(0x0B); // control change
			expect(p.status).to_equal(0xB1);            // CC, channel 1
		});

		it("uses code index number 0x3 for a song-position-pointer", _ {
			UsbEventPacket p = pack_event(Message::song_position(1000));
			expect(p.status).to_equal(0xF2);
			expect(p.code_index_number()).to_equal(0x3);
		});
	});

	context("UsbEventPacket::word", _ {
		it("is little-endian (byte 0 least significant)", _ {
			UsbEventPacket p{.header = 0x09, .status = 0x90, .data1 = 60, .data2 = 100};
			expect(p.word()).to_equal(0x643C9009u);
		});

		it("round-trips through a word", _ {
			UsbEventPacket p = pack_event(Message::note_on(3, 60, 100), 1);
			expect(UsbEventPacket::from_word(p.word())).to_equal(p);
		});
	});

	context("decode_event", _ {
		it("decodes a note-on, recovering the message and cable", _ {
			std::optional decoded = decode_event(UsbEventPacket{.header = 0x19, .status = 0x95, .data1 = 60, .data2 = 100});
			expect(decoded).to_have_value();
			expect(decoded->cable).to_equal(1);
			expect(decoded->message).to_equal(Message::note_on(5, 60, 100));
		});

		it("round-trips a packed message", _ {
			Message msg = Message::control_change(9, 74, 32);
			expect(decode_event(pack_event(msg, 0))->message).to_equal(msg);
		});

		it("reports 2/3-byte system-common messages as system status 0xF", _ {
			std::optional decoded = decode_event(UsbEventPacket{.header = 0x03, .status = 0xF2, .data1 = 0x10, .data2 = 0x20});
			expect(decoded).to_have_value();
			expect(decoded->message.kind).to_equal(Kind::SongPosition);
		});

		it("takes System Real-Time sent with code index number 0x5 as real-time, its data bytes dropped", _ {
			// Some hosts (the Windows 11 USB MIDI 2 class driver among them) send clock, start and stop with CIN 0x5
			std::optional decoded = decode_event(UsbEventPacket{.header = 0x15, .status = 0xF8, .data1 = 0x33, .data2 = 0x44});
			expect(decoded).to_have_value();
			expect(decoded->cable).to_equal(1);
			expect(decoded->message.kind).to_equal(Kind::Clock);
			expect(decoded->message.channel).to_equal(0);
			expect(decoded->message.data1).to_equal(0);
			expect(decoded->message.data2).to_equal(0);
		});

		it("leaves a single-byte SysEx end with code index number 0x5 to the SysEx parser", _ {
			expect(decode_event(UsbEventPacket{.header = 0x05, .status = 0xF7, .data1 = 0x00, .data2 = 0x00}).has_value())
			    .to_equal(false);
		});

		it("rejects SysEx fragments (low code index numbers)", _ {
			expect(decode_event(UsbEventPacket{.header = 0x04, .status = 0xF0, .data1 = 0x7E, .data2 = 0x00}).has_value())
			    .to_equal(false);
		});

		it("rejects packets whose data bytes have the high bit set", _ {
			expect(decode_event(UsbEventPacket{.header = 0x09, .status = 0x90, .data1 = 0x80, .data2 = 0x00}).has_value())
			    .to_equal(false);
		});
	});
	context("equivalence with the legacy code", _ {
		it("packs what setupUSBMessage packed", _ {
			for (const Message& m : every_message()) {
				const std::array<uint8_t, 4> f = legacy_oracle::fields(m);
				for (uint8_t cable = 0; cable < 4; cable++) {
					expect(pack_event(m, cable).word())
					    .to_equal(legacy_oracle::usb_word(f[0], f[1], f[2], f[3]) | (uint32_t{cable} << 4));
				}
			}
		});

		it("decodes what the legacy decoder decoded", _ {
			for (int cin = 0; cin < 16; cin++) {
				for (int status = 0; status <= 0xFF; status++) {
					for (const std::array<uint8_t, 2> data : {std::array<uint8_t, 2>{0x12, 0x34}, std::array<uint8_t, 2>{0x80, 0x00}}) {
						const UsbEventPacket p{.header = static_cast<uint8_t>(0x10 | cin),
						                       .status = static_cast<uint8_t>(status),
						                       .data1 = data[0],
						                       .data2 = data[1]};
						expect(decoded_fields(p)).to_equal(legacy_oracle::decode(p));
					}
				}
			}
		});
	});
});

CPPSPEC_SPEC(midi_usb_event);
