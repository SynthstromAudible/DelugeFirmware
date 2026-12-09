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
#include "midi/ump.h"
#include "support/printers/midi_message_printer.h"

#include <array>
#include <cppspec.hpp>
#include <cstdint>
#include <optional>

using namespace deluge::midi;

namespace {

/// @brief Word 0 of the packet a message converts to, or 0 when it converts to none.
uint32_t word_of(const Message& m, uint8_t group) {
	const std::optional<Ump> ump = to_ump(m, group);
	return ump ? ump->words[0] : 0;
}

/// @brief Every message the firmware's factories build.
constexpr std::array<Message, 12> kFactoryMessages{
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

} // namespace

// clang-format off
describe ump("deluge::midi::Ump and its MIDI 1.0 conversions", $ {
	it("puts a voice message in a type 0x2 packet with its group", _ {
		const std::optional<Ump> ump = to_ump(Message::note_on(5, 60, 100), 3);
		expect(ump).to_have_value();
		expect(ump->words[0]).to_equal(0x23953C64u);
		expect(ump->type()).to_equal(UmpType::Midi1ChannelVoice);
		expect(ump->group()).to_equal(3);
		expect(ump->size()).to_equal(size_t{1});
	});

	it("puts system messages in type 0x1 packets", _ {
		expect(word_of(Message::clock(), 0)).to_equal(0x10F80000u);
		expect(word_of(Message::song_position(1000), 0)).to_equal(0x10F26807u);
	});

	it("writes a 2-byte message's unused data byte as 0", _ {
		expect(word_of(Message::program_change(1, 5), 0)).to_equal(0x20C10500u);
	});

	it("drops the stale data bytes of a 1-byte message", _ {
		expect(word_of(Message::from_status(0xF6, 0x12, 0x34), 0)).to_equal(0x10F60000u);
	});

	it("masks the channel, the data bytes and the group", _ {
		expect(word_of(Message::note_on(17, 0xBC, 0xFF), 0x13)).to_equal(0x23913C7Fu);
	});

	it("makes no packet of a SysEx start or end, nor of an undefined system byte", _ {
		for (const uint8_t status : {0xF0, 0xF4, 0xF5, 0xF7, 0xF9, 0xFD}) {
			expect(to_ump(Message::from_status(status, 0, 0), 0)).not_().to_have_value();
		}
	});

	it("round-trips every factory message at groups 0 and 15", _ {
		for (const Message& m : kFactoryMessages) {
			for (const uint8_t group : {0, 15}) {
				const std::optional<Ump> ump = to_ump(m, group);
				expect(ump).to_have_value();
				expect(ump->group()).to_equal(group);
				expect(from_ump(*ump)).to_equal(std::optional{m});
			}
		}
	});

	it("reads no message from a packet that holds none", _ {
		expect(from_ump(Ump{.words = {0x30000000u}})).to_equal(std::optional<Message>{});
		expect(from_ump(Ump{.words = {0x40903C00u}})).to_equal(std::optional<Message>{});
		expect(from_ump(Ump{.words = {0x10F40000u}})).to_equal(std::optional<Message>{});
		expect(from_ump(Ump{.words = {0x20F80000u}})).to_equal(std::optional<Message>{});
		expect(from_ump(Ump{.words = {0x207F0000u}})).to_equal(std::optional<Message>{});
	});

	it("reads no message from a packet whose data bytes have the high bit set", _ {
		expect(from_ump(Ump{.words = {0x2090FF40u}})).to_equal(std::optional<Message>{});
		expect(from_ump(Ump{.words = {0x2090407Fu | 0x80u}})).to_equal(std::optional<Message>{});
	});

	it("reads the unused data bytes of a packet as 0", _ {
		expect(from_ump(Ump{.words = {0x10F81234u}})).to_equal(std::optional{Message::clock()});
		expect(from_ump(Ump{.words = {0x20C10577u}})).to_equal(std::optional{Message::program_change(1, 5)});
	});

	it("sizes each packet by its type", _ {
		constexpr std::array<size_t, 16> kSizes{1, 1, 1, 2, 2, 4, 1, 1, 2, 2, 2, 3, 3, 4, 4, 4};
		for (uint32_t t = 0; t < 16; t++) {
			expect(Ump{.words = {t << 28}}.size()).to_equal(kSizes[t]);
		}
	});
});

CPPSPEC_SPEC(ump);
