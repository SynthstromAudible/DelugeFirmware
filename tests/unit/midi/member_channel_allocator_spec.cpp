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

#include "midi/protocol/member_channel_allocator.h"

#include <cstdint>

#include <cppspec.hpp>

using namespace deluge::midi;

// clang-format off
describe member_channel_allocator("deluge::midi::MemberChannelAllocator", $ {
	it("starts with no last note and order 0 on every channel", _ {
		const MemberChannelAllocator allocator;
		for (uint8_t c = 0; c < 16; c++) {
			expect(allocator.last_note(c)).to_equal(int16_t{32767});
		}
	});

	it("gives the channel whose last note is this note, even when it holds notes", _ {
		MemberChannelAllocator allocator;
		allocator.note_off(5, 60, 3);
		ChannelUsage usage;
		usage.notes_active[5] = 2;
		expect(allocator.pick(1, 7, 60, usage, 10)).to_equal(uint8_t{5});
	});

	it("gives the channel with the fewest notes", _ {
		const MemberChannelAllocator allocator;
		ChannelUsage usage;
		usage.notes_active = {0, 2, 1, 2, 2, 2, 2, 2};
		expect(allocator.pick(1, 7, 60, usage, 0)).to_equal(uint8_t{2});
	});

	it("gives, among equal counts, the channel longest since its note-off", _ {
		MemberChannelAllocator allocator;
		allocator.note_off(1, 40, 8);
		allocator.note_off(2, 41, 3);
		allocator.note_off(3, 42, 6);
		expect(allocator.pick(1, 3, 60, ChannelUsage{}, 10)).to_equal(uint8_t{2});
	});

	it("counts the time since note-off across the 16-bit wrap", _ {
		MemberChannelAllocator allocator;
		allocator.note_off(1, 40, 0xFFF0); // 0x20 before now
		allocator.note_off(2, 41, 0x0008); // 0x08 before now
		expect(allocator.pick(1, 2, 60, ChannelUsage{}, 0x0010)).to_equal(uint8_t{1});
	});

	it("gives the lowest channel on a tie", _ {
		const MemberChannelAllocator allocator;
		expect(allocator.pick(3, 9, 60, ChannelUsage{}, 0)).to_equal(uint8_t{3});
	});

	it("groups with the shared input channel when the best channel already holds notes", _ {
		const MemberChannelAllocator allocator;
		ChannelUsage usage;
		usage.notes_active = {0, 1, 1, 1};
		usage.shared_input_channel = 2;
		expect(allocator.pick(1, 3, 60, usage, 0)).to_equal(uint8_t{2});
	});

	it("ignores the shared input channel when the best channel is free", _ {
		const MemberChannelAllocator allocator;
		ChannelUsage usage;
		usage.notes_active = {0, 1, 0, 1};
		usage.shared_input_channel = 3;
		expect(allocator.pick(1, 3, 60, usage, 0)).to_equal(uint8_t{2});
	});

	it("always gives the only channel of a one-channel range", _ {
		MemberChannelAllocator allocator;
		allocator.note_off(4, 50, 1);
		ChannelUsage usage;
		usage.notes_active[4] = 3;
		expect(allocator.pick(4, 4, 60, usage, 9)).to_equal(uint8_t{4});
	});

	it("records the note and the order a channel's note-off was at", _ {
		MemberChannelAllocator allocator;
		allocator.note_off(6, 72, 4);
		expect(allocator.last_note(6)).to_equal(int16_t{72});
		allocator.note_off(7, 73, 9);
		// Channel 6's note-off (order 4) is older than 7's (9): 6 is longer since, so it is given.
		expect(allocator.pick(6, 7, 60, ChannelUsage{}, 10)).to_equal(uint8_t{6});
	});
});
// clang-format on

CPPSPEC_SPEC(member_channel_allocator);
