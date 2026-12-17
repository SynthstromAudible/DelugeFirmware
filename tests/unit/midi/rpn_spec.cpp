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
#include "midi/protocol/rpn.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>

#include <cppspec.hpp>

using namespace deluge::midi;

namespace {

Message cc(uint8_t channel, uint8_t controller, uint8_t value) {
	return Message::control_change(channel, controller, value);
}

/// @brief Feeds CC 101 @p msb, CC 100 @p lsb on @p channel.
void select(RpnTracker& tracker, uint8_t channel, uint8_t msb, uint8_t lsb) {
	(void)tracker.feed(cc(channel, 101, msb));
	(void)tracker.feed(cc(channel, 100, lsb));
}

/// @brief The data entry's MSB, or -1 when the feed returned nothing.
int32_t msb_of(const std::optional<Rpn>& rpn) {
	return rpn ? rpn->msb() : -1;
}

} // namespace

// clang-format off
describe rpn("deluge::midi::RpnTracker", $ {
	it("ignores a message that is not a control change and keeps the selection", _ {
		RpnTracker tracker;
		select(tracker, 3, 0, 0);
		expect(tracker.feed(Message::note_on(3, 60, 100)).has_value()).to_equal(false);
		expect(tracker.feed(Message{.kind = Kind::PitchBend, .channel = 3, .data1 = 0, .data2 = 64}).has_value())
		    .to_equal(false);
		expect(tracker.feed(Message{.kind = Kind::ProgramChange, .channel = 3, .data1 = 4, .data2 = 0}).has_value())
		    .to_equal(false);
		expect(msb_of(tracker.feed(cc(3, 6, 12)))).to_equal(12);
	});

	it("returns a data entry for the selected parameter, and again for a second data entry", _ {
		RpnTracker tracker;
		select(tracker, 3, 0, 0);
		const auto first = tracker.feed(cc(3, 6, 12));
		expect(first.has_value()).to_equal(true);
		expect(first->channel).to_equal(uint8_t{3});
		expect(first->number).to_equal(uint16_t{0});
		expect(first->msb()).to_equal(uint8_t{12});
		expect(msb_of(tracker.feed(cc(3, 6, 7)))).to_equal(7);
	});

	it("clears the selection on any other controller below 120", _ {
		RpnTracker tracker;
		select(tracker, 3, 0, 6);
		(void)tracker.feed(cc(3, 7, 100));
		expect(msb_of(tracker.feed(cc(3, 6, 5)))).to_equal(-1);
	});

	it("keeps the selection across a channel mode message", _ {
		RpnTracker tracker;
		select(tracker, 3, 0, 0);
		(void)tracker.feed(cc(3, 121, 0));
		expect(msb_of(tracker.feed(cc(3, 6, 5)))).to_equal(5);
	});

	it("returns nothing for a data entry with nothing selected", _ {
		RpnTracker tracker;
		expect(msb_of(tracker.feed(cc(0, 6, 5)))).to_equal(-1);
	});

	it("keeps each channel's selection apart", _ {
		RpnTracker tracker;
		select(tracker, 3, 0, 0);
		expect(msb_of(tracker.feed(cc(4, 6, 5)))).to_equal(-1);
		expect(msb_of(tracker.feed(cc(3, 6, 5)))).to_equal(5);
	});

	it("numbers the parameter MSB times 128 plus LSB", _ {
		RpnTracker tracker;
		select(tracker, 0, 1, 2);
		expect(tracker.feed(cc(0, 6, 1))->number).to_equal(uint16_t{130});
	});

	it("scales the value to 32 bits from minimum through centre to maximum", _ {
		expect(Rpn::from_msb(0, 0, 0).value).to_equal(uint32_t{0});
		expect(Rpn::from_msb(0, 0, 64).value).to_equal(uint32_t{0x80000000});
		uint32_t last = 0;
		for (uint8_t m = 1; m < 128; m++) {
			const uint32_t v = Rpn::from_msb(0, 0, m).value;
			expect(v).to_be_greater_than(last);
			last = v;
		}
	});

	it("gives back the MSB it was made from", _ {
		for (uint8_t m = 0; m < 128; m++) {
			expect(Rpn::from_msb(0, 0, m).msb()).to_equal(m);
		}
	});

	it("sends one RPN value as five controllers, ending with the null RPN", _ {
		const auto messages = rpn_messages(4, 6, 7);
		const std::array<Message, 5> want{cc(4, 100, 6), cc(4, 101, 0), cc(4, 6, 7), cc(4, 100, 0x7F),
		                                  cc(4, 101, 0x7F)};
		for (size_t i = 0; i < want.size(); i++) {
			expect(messages[i].status_byte()).to_equal(want[i].status_byte());
			expect(messages[i].data1).to_equal(want[i].data1);
			expect(messages[i].data2).to_equal(want[i].data2);
		}
	});
});
// clang-format on

CPPSPEC_SPEC(rpn);
