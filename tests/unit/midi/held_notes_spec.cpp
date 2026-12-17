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

#include "midi/message.h"
#include "midi/protocol/held_notes.h"

#include <cstddef>
#include <cstdint>
#include <vector>

#include <cppspec.hpp>

using namespace deluge::midi;

namespace {

std::vector<int32_t> held_on(const HeldNotes& held, uint8_t channel) {
	std::vector<int32_t> notes;
	held.for_each(channel, [&](uint8_t note) { notes.push_back(note); });
	return notes;
}

} // namespace

// clang-format off
describe held_notes("deluge::midi::HeldNotes", $ {
	it("holds a note from its note-on to its note-off", _ {
		HeldNotes held;
		held.feed(Message::note_on(3, 60, 100));
		expect(held.held(3, 60)).to_equal(true);
		held.feed(Message::note_off(3, 60, 64));
		expect(held.held(3, 60)).to_equal(false);
	});

	it("takes a note-on of velocity 0 as a note-off", _ {
		HeldNotes held;
		held.feed(Message::note_on(3, 60, 100));
		held.feed(Message::note_on(3, 60, 0));
		expect(held.held(3, 60)).to_equal(false);
	});

	it("clears a channel on All Notes Off of value 0, and only that channel", _ {
		HeldNotes held;
		held.feed(Message::note_on(3, 60, 100));
		held.feed(Message::note_on(3, 64, 100));
		held.feed(Message::note_on(4, 60, 100));
		held.feed(Message::control_change(3, 123, 0));
		expect(held_on(held, 3).size()).to_equal(size_t{0});
		expect(held.held(4, 60)).to_equal(true);
	});

	it("keeps its notes on All Notes Off of another value and on All Sound Off, as the receiver does", _ {
		HeldNotes held;
		held.feed(Message::note_on(3, 60, 100));
		held.feed(Message::control_change(3, 123, 1));
		held.feed(Message::control_change(3, 120, 0));
		expect(held.held(3, 60)).to_equal(true);
	});

	it("keeps channels and notes apart, and lists a channel's notes in order", _ {
		HeldNotes held;
		held.feed(Message::note_on(3, 64, 100));
		held.feed(Message::note_on(3, 0, 100));
		held.feed(Message::note_on(3, 127, 100));
		held.feed(Message::note_on(5, 64, 100));
		expect(held_on(held, 3)).to_equal(std::vector<int32_t>{0, 64, 127});
		expect(held_on(held, 5)).to_equal(std::vector<int32_t>{64});
		held.clear(3);
		expect(held_on(held, 3).size()).to_equal(size_t{0});
		expect(held.held(5, 64)).to_equal(true);
	});

	it("ignores other controllers and other messages", _ {
		HeldNotes held;
		held.feed(Message::note_on(3, 60, 100));
		held.feed(Message::control_change(3, 7, 0));
		held.feed(Message::poly_aftertouch(3, 60, 0));
		expect(held.held(3, 60)).to_equal(true);
	});
});
// clang-format on

CPPSPEC_SPEC(held_notes);
