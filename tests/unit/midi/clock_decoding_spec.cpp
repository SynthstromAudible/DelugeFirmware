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
#include "midi/protocol/clock.h"

#include <cstdint>
#include <optional>
#include <utility>

#include <cppspec.hpp>

using namespace deluge::midi;

namespace {

constexpr uint32_t kStamp = 0xDEADBEEF;

} // namespace

// clang-format off
describe clock_decoding("deluge::midi::decode_clock", $ {
	it("gives each timing message its kind and the stamp it arrived with", _ {
		const std::pair<Message, ClockEventKind> cases[] = {
		    {Message::clock(), ClockEventKind::Tick},
		    {Message::start(), ClockEventKind::Start},
		    {Message::continue_playback(), ClockEventKind::Continue},
		    {Message::stop(), ClockEventKind::Stop},
		};
		for (const auto& [message, kind] : cases) {
			const std::optional<ClockEvent> event = decode_clock(message, kStamp);
			expect(event.has_value()).to_be_true();
			if (event) {
				expect(event->kind).to_equal(kind);
				expect(event->stamp).to_equal(kStamp);
				expect(event->song_position).to_equal(uint16_t{0});
			}
		}
	});

	it("gives a song position its 14-bit position", _ {
		for (const uint16_t position : {uint16_t{0}, uint16_t{2309}, uint16_t{16383}}) {
			const std::optional<ClockEvent> event = decode_clock(Message::song_position(position), kStamp);
			expect(event.has_value()).to_be_true();
			if (event) {
				expect(event->kind).to_equal(ClockEventKind::SongPosition);
				expect(event->song_position).to_equal(position);
				expect(event->stamp).to_equal(kStamp);
			}
		}
	});

	it("gives nothing for any other message", _ {
		const Message others[] = {
		    Message::note_on(0, 60, 100),
		    Message::control_change(3, 7, 100),
		    Message{.kind = Kind::TuneRequest, .channel = 0, .data1 = 0, .data2 = 0},
		    Message{.kind = Kind::ActiveSensing, .channel = 0, .data1 = 0, .data2 = 0},
		};
		for (const Message& message : others) {
			expect(decode_clock(message, kStamp).has_value()).to_be_false();
		}
	});
});
// clang-format on

CPPSPEC_SPEC(clock_decoding);
