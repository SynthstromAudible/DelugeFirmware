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

#include "midi/sysex_reassembler.h"
#include "midi/ump.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <optional>
#include <utility>
#include <vector>

#include <cppspec.hpp>

using namespace deluge::midi;

namespace {

/// @brief A SysEx7 packet's status nibble.
enum class Status : uint8_t { Complete = 0, Start = 1, Continue = 2, End = 3 };

/// @brief A type-0x3 packet on group 0 carrying @p bytes (count taken from their number, which may exceed 6 to build a
///        malformed packet; only the first six are written).
Ump chunk(Status status, std::initializer_list<uint8_t> bytes) {
	std::array<uint8_t, 6> b{};
	size_t i = 0;
	for (const uint8_t byte : bytes) {
		if (i < b.size()) {
			b[i] = byte;
		}
		i++;
	}
	const uint32_t count = static_cast<uint32_t>(bytes.size());
	return Ump{.words = {(0x3u << 28) | (uint32_t{std::to_underlying(status)} << 20) | (count << 16)
	                         | (uint32_t{b[0]} << 8) | b[1],
	                     (uint32_t{b[2]} << 24) | (uint32_t{b[3]} << 16) | (uint32_t{b[4]} << 8) | b[5]}};
}

/// @brief Feeds @p packets and collects every delivered message.
std::vector<std::vector<uint8_t>> feed(SysexReassembler& r, std::initializer_list<Ump> packets) {
	std::vector<std::vector<uint8_t>> out;
	for (const Ump& p : packets) {
		if (const auto message = r.push(p)) {
			out.emplace_back(message->begin(), message->end());
		}
	}
	return out;
}

/// @brief Pushes @p n payload bytes of 0x01 as a Start and Continues, without an End.
void push_payload(SysexReassembler& r, size_t n) {
	size_t sent = 0;
	bool first = true;
	while (sent < n) {
		const size_t k = std::min<size_t>(6, n - sent);
		std::vector<uint8_t> b(k, 0x01);
		Ump p = chunk(first ? Status::Start : Status::Continue, {});
		p.words[0] |= uint32_t(k) << 16;
		p.words[0] |= (k > 0 ? 0x01u << 8 : 0) | (k > 1 ? 0x01u : 0);
		p.words[1] =
		    (k > 2 ? 0x01u << 24 : 0) | (k > 3 ? 0x01u << 16 : 0) | (k > 4 ? 0x01u << 8 : 0) | (k > 5 ? 1u : 0);
		(void)r.push(p);
		first = false;
		sent += k;
	}
}

using Messages = std::vector<std::vector<uint8_t>>;

} // namespace

// clang-format off
describe sysex_reassembler("deluge::midi::SysexReassembler", $ {
	it("delivers a Complete packet framed by F0 and F7", _ {
		SysexReassembler r;
		expect(feed(r, {chunk(Status::Complete, {0x7E, 0x7F, 0x06, 0x01})}))
		    .to_equal(Messages{{0xF0, 0x7E, 0x7F, 0x06, 0x01, 0xF7}});
	});

	it("delivers Start, Continue and End in order", _ {
		SysexReassembler r;
		expect(feed(r, {chunk(Status::Start, {1, 2, 3, 4, 5, 6}), chunk(Status::Continue, {7, 8, 9, 10, 11, 12}),
		                chunk(Status::End, {13, 14})}))
		    .to_equal(Messages{{0xF0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 0xF7}});
	});

	it("delivers an empty Complete as F0 F7", _ {
		SysexReassembler r;
		expect(feed(r, {chunk(Status::Complete, {})})).to_equal(Messages{{0xF0, 0xF7}});
	});

	it("drops a Continue or End with nothing open", _ {
		SysexReassembler r;
		expect(feed(r, {chunk(Status::Continue, {1}), chunk(Status::End, {2}), chunk(Status::Complete, {3})}))
		    .to_equal(Messages{{0xF0, 3, 0xF7}});
	});

	it("discards an unfinished message at the next Start or Complete", _ {
		SysexReassembler r;
		expect(feed(r, {chunk(Status::Start, {1, 2}), chunk(Status::Complete, {0x7E})}))
		    .to_equal(Messages{{0xF0, 0x7E, 0xF7}});
	});

	it("delivers the largest message whole", _ {
		SysexReassembler r;
		push_payload(r, SysexReassembler::kCapacity - 2);
		const auto message = r.push(chunk(Status::End, {}));
		expect(message).to_have_value();
		expect(message->size()).to_equal(SysexReassembler::kCapacity);
		expect(message->front()).to_equal(uint8_t{0xF0});
		expect(message->back()).to_equal(uint8_t{0xF7});
	});

	it("drops an overflowing message and everything up to the next Start or Complete", _ {
		SysexReassembler r;
		push_payload(r, SysexReassembler::kCapacity - 1);
		expect(feed(r, {chunk(Status::Continue, {1}), chunk(Status::End, {2}), chunk(Status::Complete, {3})}))
		    .to_equal(Messages{{0xF0, 3, 0xF7}});
	});

	it("drops a message that overflows on its End, and answers the next", _ {
		SysexReassembler r;
		push_payload(r, SysexReassembler::kCapacity - 2);
		expect(feed(r, {chunk(Status::End, {1}), chunk(Status::Continue, {2}), chunk(Status::End, {3}),
		                chunk(Status::Complete, {4})}))
		    .to_equal(Messages{{0xF0, 4, 0xF7}});
	});

	it("drops a packet with a reserved status and keeps the open message", _ {
		SysexReassembler r;
		expect(feed(r, {chunk(Status::Start, {1, 2}), chunk(static_cast<Status>(4), {9}),
		                chunk(static_cast<Status>(15), {9}), chunk(Status::End, {3})}))
		    .to_equal(Messages{{0xF0, 1, 2, 3, 0xF7}});
	});

	it("drops a malformed packet and keeps the open message", _ {
		SysexReassembler r;
		const Ump voice{.words = {0x20903C40}};
		expect(feed(r, {chunk(Status::Start, {1, 2}), chunk(Status::Continue, {9, 9, 9, 9, 9, 9, 9}), voice,
		                chunk(Status::End, {3})}))
		    .to_equal(Messages{{0xF0, 1, 2, 3, 0xF7}});
	});
});
// clang-format on

CPPSPEC_SPEC(sysex_reassembler);
