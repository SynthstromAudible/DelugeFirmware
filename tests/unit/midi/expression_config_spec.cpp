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
#include "midi/protocol/expression_config.h"
#include "midi/protocol/expression_input.h"
#include "midi/protocol/rpn.h"

#include <cstddef>
#include <cstdint>
#include <vector>

#include <cppspec.hpp>

using namespace deluge::midi;

namespace {

/// @brief Each message's status and data bytes, in order.
std::vector<uint8_t> wire_of(const std::vector<Message>& messages) {
	std::vector<uint8_t> bytes;
	for (const Message& m : messages) {
		bytes.push_back(m.status_byte());
		bytes.push_back(m.data1);
		bytes.push_back(m.data2);
	}
	return bytes;
}

} // namespace

// clang-format off
describe expression_config("deluge::midi::ExpressionConfig", $ {
	it("announces each output zone that is on, lower first", _ {
		ExpressionConfig config;
		(void)config.set_zones(Direction::Out, 5, 10);
		std::vector<Message> sent;
		config.announce_output_zones([&](const Message& m) { sent.push_back(m); });
		std::vector<Message> want;
		for (const Message& m : rpn_messages(0, kRpnMpeConfiguration, 5)) {
			want.push_back(m);
		}
		for (const Message& m : rpn_messages(15, kRpnMpeConfiguration, 5)) {
			want.push_back(m);
		}
		expect(wire_of(sent)).to_equal(wire_of(want));

		(void)config.set_zones(Direction::Out, 0, 15);
		sent.clear();
		config.announce_output_zones([&](const Message& m) { sent.push_back(m); });
		expect(sent.size()).to_equal(size_t{0});
	});

	it("gives the MPE port's zones", _ {
		const ExpressionConfig mpe = ExpressionConfig::mpe_port();
		for (const Direction direction : {Direction::In, Direction::Out}) {
			expect(mpe.zones(direction).lower_last_member()).to_equal(uint8_t{7});
			expect(mpe.zones(direction).upper_last_member()).to_equal(uint8_t{8});
		}
		const ExpressionConfig plain;
		expect(plain.zones(Direction::In).lower_last_member()).to_equal(uint8_t{0});
		expect(plain.zones(Direction::In).upper_last_member()).to_equal(uint8_t{15});
	});

	it("reports the channels a zone change moves", _ {
		ExpressionConfig config;
		const Effects effects = config.set_zones(Direction::In, 3, 15);
		expect(effects.zones_changed).to_be_true();
		expect(static_cast<int>(effects.moved & 0b1110)).to_equal(0b1110);
	});
});
// clang-format on

CPPSPEC_SPEC(expression_config);
