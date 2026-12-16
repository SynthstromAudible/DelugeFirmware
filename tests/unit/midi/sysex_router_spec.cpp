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

#include "midi/protocol/sysex_router.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <utility>
#include <variant>
#include <vector>

#include <cppspec.hpp>

using namespace deluge::midi;

namespace {

using Bytes = std::vector<uint8_t>;

std::optional<SysexRequest> route(const Bytes& message) {
	return route_sysex(std::span<const uint8_t>{message});
}

bool is_identity(const std::optional<SysexRequest>& request) {
	return request && std::holds_alternative<IdentityRequest>(*request);
}

std::optional<DelugeCommand> command_of(const std::optional<SysexRequest>& request) {
	if (request && std::holds_alternative<DelugeCommand>(*request)) {
		return std::get<DelugeCommand>(*request);
	}
	return std::nullopt;
}

Bytes bytes_of(std::span<const uint8_t> span) {
	return {span.begin(), span.end()};
}

} // namespace

// clang-format off
describe sysex_router("deluge::midi::route_sysex", $ {
	it("takes a universal identity request to any device", _ {
		expect(is_identity(route({0xF0, 0x7E, 0x7F, 0x06, 0x01, 0xF7}))).to_be_true();
	});

	it("ignores other universal messages to any device, and identity requests to one device", _ {
		for (const Bytes& message : {Bytes{0xF0, 0x7E, 0x7F, 0x06, 0x02, 0xF7}, Bytes{0xF0, 0x7E, 0x7F, 0x07, 0x01, 0xF7},
		                             Bytes{0xF0, 0x7E, 0x10, 0x06, 0x01, 0xF7}}) {
			expect(route(message).has_value()).to_be_false();
		}
	});

	it("takes a command under the Deluge ID, its payload from the command through the F7", _ {
		const Bytes message{0xF0, 0x00, 0x21, 0x7B, 0x01, 0x03, 0x0A, 0x0B, 0xF7};
		const std::optional<DelugeCommand> command = command_of(route(message));
		expect(command.has_value()).to_be_true();
		if (command) {
			expect(command->id).to_equal(SysexId::Deluge);
			expect(command->command).to_equal(uint8_t{0x03});
			expect(bytes_of(command->payload)).to_equal(Bytes{0x03, 0x0A, 0x0B, 0xF7});
		}
	});

	it("takes a command under the old developer ID", _ {
		const Bytes message{0xF0, 0x7D, 0x04, 0xF7};
		const std::optional<DelugeCommand> command = command_of(route(message));
		expect(command.has_value()).to_be_true();
		if (command) {
			expect(command->id).to_equal(SysexId::Developer);
			expect(command->command).to_equal(uint8_t{0x04});
			expect(bytes_of(command->payload)).to_equal(Bytes{0x04, 0xF7});
		}
	});

	it("ignores a message too short for its form, reading nothing past it", _ {
		for (const Bytes& message : {Bytes{0xF0, 0x7E, 0x7F, 0x06}, Bytes{0xF0, 0x00, 0x21, 0x7B, 0x01},
		                             Bytes{0xF0, 0x7D}, Bytes{0xF0, 0x7E, 0x7F}, Bytes{}, Bytes{0xF0, 0xF7}}) {
			expect(route(message).has_value()).to_be_false();
		}
	});

	it("ignores other manufacturers", _ {
		for (const Bytes& message : {Bytes{0xF0, 0x41, 0x10, 0x42, 0xF7}, Bytes{0xF0, 0x00, 0x20, 0x29, 0x02, 0xF7}}) {
			expect(route(message).has_value()).to_be_false();
		}
	});

	it("builds the identity reply with the version given", _ {
		const auto reply = identity_reply(1, 2, 3);
		expect(Bytes(reply.begin(), reply.end()))
		    .to_equal(Bytes{0xF0, 0x7E, 0x7F, 0x06, 0x02, 0x00, 0x21, 0x7B, 0x01, 0x00, 0x00, 0x00, 0x01, 0x02, 0x03,
		                    0x00, 0xF7});
	});

	it("answers a ping with pong, echoing the byte after the command, or 0 when there is none", _ {
		const std::pair<Bytes, uint8_t> cases[] = {
		    {{0xF0, 0x00, 0x21, 0x7B, 0x01, 0x00, 0x2A, 0xF7}, 0x2A},
		    {{0xF0, 0x00, 0x21, 0x7B, 0x01, 0x00, 0xF7}, 0x00},
		    {{0xF0, 0x7D, 0x00, 0x2A, 0xF7}, 0x2A},
		    {{0xF0, 0x7D, 0x00, 0xF7}, 0x00},
		};
		for (const auto& [ping, echo] : cases) {
			const std::optional<DelugeCommand> command = command_of(route(ping));
			expect(command.has_value()).to_be_true();
			if (command) {
				const auto reply = ping_reply(*command);
				expect(Bytes(reply.begin(), reply.end()))
				    .to_equal(Bytes{0xF0, 0x00, 0x21, 0x7B, 0x01, 0x7F, echo, 0xF7});
			}
		}
	});

	it("puts a reply under the developer ID by swapping its Deluge header for F0 7D", _ {
		const Bytes pong{0xF0, 0x00, 0x21, 0x7B, 0x01, 0x7F, 0x2A, 0xF7};
		const SysexParts developer = reply_header(SysexId::Developer, pong);
		expect(bytes_of(developer.head)).to_equal(Bytes{0xF0, 0x7D});
		expect(bytes_of(developer.tail)).to_equal(Bytes{0x7F, 0x2A, 0xF7});
		const SysexParts deluge = reply_header(SysexId::Deluge, pong);
		expect(bytes_of(deluge.head)).to_equal(pong);
		expect(deluge.tail.size()).to_equal(size_t{0});
	});

	it("leaves a reply without the Deluge header as it is, whichever ID", _ {
		const auto identity = identity_reply(1, 2, 3);
		// ROLI's ID shares the Deluge's first two bytes; Novation's shares one
		const Bytes lumi{0xF0, 0x00, 0x21, 0x10, 0x77, 0x00, 0x10, 0x40, 0xF7};
		const Bytes novation{0xF0, 0x00, 0x20, 0x29, 0x02, 0x0F, 0xF7};
		for (const Bytes& message : {Bytes(identity.begin(), identity.end()), lumi, novation}) {
			const SysexParts parts = reply_header(SysexId::Developer, message);
			expect(bytes_of(parts.head)).to_equal(message);
			expect(parts.tail.size()).to_equal(size_t{0});
		}
	});
});
// clang-format on

CPPSPEC_SPEC(sysex_router);
