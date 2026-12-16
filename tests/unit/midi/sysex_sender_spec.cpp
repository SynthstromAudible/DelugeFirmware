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
#include "midi/sysex_sender.h"
#include "midi/ump.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <utility>
#include <vector>

#include <cppspec.hpp>

using namespace deluge::midi;

namespace {

using Bytes = std::vector<uint8_t>;

/// @brief A SysEx of @p length bytes, framed, its payload counting up.
Bytes sysex_of(size_t length) {
	Bytes out(length, 0);
	for (size_t i = 0; i < length; i++) {
		out[i] = static_cast<uint8_t>(i & 0x7F);
	}
	out.front() = 0xF0;
	out.back() = 0xF7;
	return out;
}

/// @brief Every packet a chunker gives.
std::vector<Ump> chunks(const Bytes& sysex, uint8_t group) {
	Sysex7Chunker chunker{sysex, group};
	std::vector<Ump> out;
	while (const auto packet = chunker.next()) {
		out.push_back(*packet);
	}
	return out;
}

/// @brief The packets' words, which the spec library can print.
std::vector<std::array<uint32_t, 4>> words_of(const std::vector<Ump>& packets) {
	std::vector<std::array<uint32_t, 4>> out;
	for (const Ump& p : packets) {
		out.push_back(p.words);
	}
	return out;
}

uint8_t status_of(const Ump& p) {
	return (p.words[0] >> 20) & 0x0F;
}
uint8_t count_of(const Ump& p) {
	return (p.words[0] >> 16) & 0x0F;
}

/// @brief The payload bytes a run of type-0x3 packets carries, framed by F0 and F7.
Bytes payload_of(const std::vector<Ump>& packets) {
	Bytes out{0xF0};
	for (const Ump& p : packets) {
		const uint8_t b[6] = {
		    static_cast<uint8_t>(p.words[0] >> 8),  static_cast<uint8_t>(p.words[0]),
		    static_cast<uint8_t>(p.words[1] >> 24), static_cast<uint8_t>(p.words[1] >> 16),
		    static_cast<uint8_t>(p.words[1] >> 8),  static_cast<uint8_t>(p.words[1]),
		};
		out.insert(out.end(), b, b + count_of(p));
	}
	out.push_back(0xF7);
	return out;
}

/// @brief A write that records what it takes, at most @p room packets per pump (refusing any larger batch).
struct FakeWrite {
	size_t room = SIZE_MAX;
	size_t taken_this_pump = 0;
	std::vector<size_t> batches;
	std::vector<Ump> packets;

	bool operator()(std::span<const Ump> batch) {
		if (taken_this_pump + batch.size() > room) {
			return false;
		}
		taken_this_pump += batch.size();
		batches.push_back(batch.size());
		packets.insert(packets.end(), batch.begin(), batch.end());
		return true;
	}
	void next_pump() { taken_this_pump = 0; }
};

/// @brief Sends @p sysex through a sender and an unlimited write; the packets written.
std::vector<Ump> send_all(const Bytes& sysex) {
	SysexSender sender;
	FakeWrite write;
	(void)sender.start(sysex, 0);
	sender.pump(write);
	return write.packets;
}

} // namespace

// clang-format off
describe sysex_sender("deluge::midi::SysexSender", $ {
	it("chunks F0 F7 into one empty Complete", _ {
		const auto packets = chunks({0xF0, 0xF7}, 0);
		expect(packets.size()).to_equal(size_t{1});
		expect(status_of(packets[0])).to_equal(uint8_t{0});
		expect(count_of(packets[0])).to_equal(uint8_t{0});
	});

	it("chunks one to six payload bytes into one Complete", _ {
		for (size_t n = 1; n <= 6; n++) {
			const auto packets = chunks(sysex_of(n + 2), 0);
			expect(packets.size()).to_equal(size_t{1});
			expect(status_of(packets[0])).to_equal(uint8_t{0});
			expect(count_of(packets[0])).to_equal(static_cast<uint8_t>(n));
		}
	});

	it("chunks seven payload bytes into a Start of six and an End of one", _ {
		const auto packets = chunks(sysex_of(9), 0);
		expect(packets.size()).to_equal(size_t{2});
		expect(status_of(packets[0])).to_equal(uint8_t{1});
		expect(count_of(packets[0])).to_equal(uint8_t{6});
		expect(status_of(packets[1])).to_equal(uint8_t{3});
		expect(count_of(packets[1])).to_equal(uint8_t{1});
	});

	it("chunks thirteen payload bytes into a Start, a Continue and an End", _ {
		const auto packets = chunks(sysex_of(15), 0);
		expect(packets.size()).to_equal(size_t{3});
		expect(status_of(packets[1])).to_equal(uint8_t{2});
		expect(status_of(packets[2])).to_equal(uint8_t{3});
		expect(count_of(packets[2])).to_equal(uint8_t{1});
	});

	it("chunks the largest reply into 171 packets of type 0x3 on the group", _ {
		const auto packets = chunks(sysex_of(1024), 5);
		expect(packets.size()).to_equal(size_t{171});
		uint8_t largest = 0;
		for (const Ump& p : packets) {
			expect(std::to_underlying(p.type())).to_equal(std::to_underlying(UmpType::Data64));
			expect(p.group()).to_equal(uint8_t{5});
			largest = std::max(largest, count_of(p));
		}
		expect(largest).to_equal(uint8_t{6});
		expect(payload_of(packets)).to_equal(sysex_of(1024));
	});

	it("masks payload bytes to seven bits, as a SysEx7 packet carries", _ {
		const auto packets = chunks({0xF0, 0x81, 0xFF, 0x7F, 0xF7}, 0);
		expect(payload_of(packets)).to_equal(Bytes{0xF0, 0x01, 0x7F, 0x7F, 0xF7});
	});

	it("refuses a start while busy, too large, or unframed", _ {
		SysexSender sender;
		expect(sender.start(sysex_of(SysexSender::kCapacity + 1), 0)).to_equal(false);
		expect(sender.start(Bytes{0xF0, 0x01, 0x02}, 0)).to_equal(false);
		expect(sender.start(Bytes{0x01, 0x02, 0xF7}, 0)).to_equal(false);
		expect(sender.start(sysex_of(20), 0)).to_equal(true);
		expect(sender.busy()).to_equal(true);
		expect(sender.start(sysex_of(20), 0)).to_equal(false);
	});

	it("joins a head and a tail", _ {
		SysexSender sender;
		FakeWrite write;
		expect(sender.start(Bytes{0xF0, 0x7D}, Bytes{0x01, 0x02, 0xF7}, 0)).to_equal(true);
		sender.pump(write);
		expect(payload_of(write.packets)).to_equal(Bytes{0xF0, 0x7D, 0x01, 0x02, 0xF7});
	});

	it("writes the largest reply in batches of eight, then is idle", _ {
		SysexSender sender;
		FakeWrite write;
		(void)sender.start(sysex_of(1024), 0);
		sender.pump(write);
		std::vector<size_t> want(21, 8); // 171 packets
		want.push_back(3);
		expect(write.batches).to_equal(want);
		expect(sender.busy()).to_equal(false);
	});

	it("writes what the room takes and resumes where it stopped", _ {
		SysexSender sender;
		FakeWrite write{.room = 10};
		(void)sender.start(sysex_of(1024), 0);
		size_t pumps = 0;
		while (sender.busy() && pumps < 100) {
			write.next_pump();
			sender.pump(write);
			expect(write.taken_this_pump).to_equal(sender.busy() ? size_t{10} : size_t{1});
			pumps++;
		}
		expect(pumps).to_equal(size_t{18});
		expect(words_of(write.packets)).to_equal(words_of(chunks(sysex_of(1024), 0)));
	});

	it("leaves its place when every write is refused", _ {
		SysexSender sender;
		FakeWrite refusing{.room = 0};
		(void)sender.start(sysex_of(100), 0);
		sender.pump(refusing);
		expect(refusing.packets.size()).to_equal(size_t{0});
		FakeWrite write;
		sender.pump(write);
		expect(words_of(write.packets)).to_equal(words_of(chunks(sysex_of(100), 0)));
	});

	it("sends every length whole", _ {
		for (size_t n = 2; n <= 200; n++) {
			SysexReassembler reassembler;
			std::optional<Bytes> got;
			for (const Ump& p : send_all(sysex_of(n))) {
				if (const auto message = reassembler.push(p)) {
					got = Bytes(message->begin(), message->end());
				}
			}
			expect(got).to_equal(std::optional<Bytes>{sysex_of(n)});
		}
		expect(payload_of(send_all(sysex_of(SysexSender::kCapacity)))).to_equal(sysex_of(SysexSender::kCapacity));
	});

	it("is idle after abandon and starts again", _ {
		SysexSender sender;
		(void)sender.start(sysex_of(100), 0);
		sender.abandon();
		expect(sender.busy()).to_equal(false);
		expect(sender.start(sysex_of(100), 0)).to_equal(true);
	});
});
// clang-format on

CPPSPEC_SPEC(sysex_sender);
