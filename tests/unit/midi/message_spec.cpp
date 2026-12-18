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

#include "legacy_oracle.h"
#include "support/printers/midi_message_printer.h"

#include <array>
#include <cstdint>

#include <cppspec.hpp>

import deluge.midi.wire;

using namespace deluge::midi;

// clang-format off
describe message("deluge::midi::Message, a typed MIDI 1.0 message", $ {
	it("round-trips every status byte, keeping the data bytes", _ {
		for (int s = 0x80; s <= 0xFF; s++) {
			const auto status = static_cast<uint8_t>(s);
			const Message m = Message::from_status(status, 0x12, 0x34);
			expect(m.status_byte()).to_equal(status);
			expect(m.data1).to_equal(0x12);
			expect(m.data2).to_equal(0x34);
			expect(m.is_system()).to_equal(s >= 0xF0);
			if (m.is_system()) {
				expect(m.channel).to_equal(0);
			}
		}
	});

	it("builds with its factories what the legacy factories built", _ {
		using Fields = std::array<uint8_t, 4>;
		expect(legacy_oracle::fields(Message::note_on(5, 60, 100))).to_equal(Fields{0x9, 5, 60, 100});
		expect(legacy_oracle::fields(Message::note_off(5, 60, 64))).to_equal(Fields{0x8, 5, 60, 64});
		expect(legacy_oracle::fields(Message::poly_aftertouch(1, 60, 9))).to_equal(Fields{0xA, 1, 60, 9});
		expect(legacy_oracle::fields(Message::control_change(9, 74, 32))).to_equal(Fields{0xB, 9, 74, 32});
		expect(legacy_oracle::fields(Message::program_change(1, 5))).to_equal(Fields{0xC, 1, 5, 0});
		expect(legacy_oracle::fields(Message::channel_aftertouch(2, 7))).to_equal(Fields{0xD, 2, 7, 0});
		expect(legacy_oracle::fields(Message::pitch_bend(3, 0x2001))).to_equal(Fields{0xE, 3, 0x01, 0x40});
		expect(legacy_oracle::fields(Message::clock())).to_equal(Fields{0xF, 0x8, 0, 0});
		expect(legacy_oracle::fields(Message::start())).to_equal(Fields{0xF, 0xA, 0, 0});
		expect(legacy_oracle::fields(Message::continue_playback())).to_equal(Fields{0xF, 0xB, 0, 0});
		expect(legacy_oracle::fields(Message::stop())).to_equal(Fields{0xF, 0xC, 0, 0});
		expect(legacy_oracle::fields(Message::song_position(1000))).to_equal(Fields{0xF, 0x2, 0x68, 0x07});
	});

	it("reads back a bend and a song position", _ {
		expect(Message::pitch_bend(3, 0x2001).bend()).to_equal(0x2001);
		expect(Message::song_position(1000).song_position()).to_equal(1000);
	});

	it("does not mask an out-of-range channel into the status byte", _ {
		expect(Message::note_on(32, 60, 100).status_byte()).to_equal(0xB0);
	});

	it("counts each status's bytes as the legacy table did", _ {
		for (int s = 0; s <= 0xFF; s++) {
			const auto status = static_cast<uint8_t>(s);
			expect(bytes_per_status(status)).to_equal(legacy_oracle::bytes_per_status(status));
		}
	});
});

CPPSPEC_SPEC(message);
