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
#include <vector>

using namespace deluge::midi;

namespace {

// Packing happens at compile time when its inputs are known, and inline on the send path.
static_assert(pack_event(Message::note_on(5, 60, 100), 1).word() == 0x643C9519u);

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
	});
});

CPPSPEC_SPEC(midi_usb_event);
