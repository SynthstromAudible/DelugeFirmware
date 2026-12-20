// The MIDI debug cable's drain: the sysex framing of the event ring's frames, and the level command's hash.
#include "io/debug/event_drain.h"
#include "support/spec_main.h"
#include <cppspec.hpp>

import std;

// clang-format off
describe event_drain("the event drain's sysex", ${
	it("wraps the frames, packed 8 to 7, in the debug namespace's event-frames message", _ {
		std::array<std::uint8_t, 64> out{};
		const std::array<std::uint8_t, 3> frames{0x02, 0x81, 0x7F};
		const std::size_t n = deluge::debug::drainPacket(out, frames);
		// The header, then one group: its high bits (bit 1 set, for 0x81), then each byte's low 7 bits.
		const std::vector<std::uint8_t> want{0xF0, 0x00, 0x21, 0x7B, 0x01, 0x03, 0x41, 0x02, 0x02, 0x01, 0x7F, 0xF7};
		expect(std::vector<std::uint8_t>(out.begin(), out.begin() + static_cast<std::ptrdiff_t>(n))).to_equal(want);
	});

	it("packs a second group after seven bytes", _ {
		std::array<std::uint8_t, 64> out{};
		const std::array<std::uint8_t, 8> frames{0x80, 1, 2, 3, 4, 5, 6, 0xFF};
		const std::size_t n = deluge::debug::drainPacket(out, frames);
		const std::vector<std::uint8_t> want{0xF0, 0x00, 0x21, 0x7B, 0x01, 0x03, 0x41, 0x01, 0x00, 1, 2, 3, 4,
		                                     5,    6,    0x01, 0x7F, 0xF7};
		expect(std::vector<std::uint8_t>(out.begin(), out.begin() + static_cast<std::ptrdiff_t>(n))).to_equal(want);
	});

	it("gives 0 when the frames do not fit", _ {
		std::array<std::uint8_t, 8> out{};
		const std::array<std::uint8_t, 7> frames{};
		expect(deluge::debug::drainPacket(out, frames)).to_equal(std::size_t{0});
	});

	it("sizes a message's bound as drainPacket fills it", _ {
		std::array<std::uint8_t, 1024> out{};
		const std::vector<std::uint8_t> frames(512, 0x55);
		expect(deluge::debug::drainPacket(out, frames)).to_equal(deluge::debug::drainPacketMax(512));
	});

	it("reads a level command's hash from five 7-bit bytes, low first", _ {
		const std::array<std::uint8_t, 5> b{0x67, 0x7B, 0x7E, 0x69, 0x01};
		expect(deluge::debug::hashFrom7Bit(b)).to_equal(std::uint32_t{0x1d3fbde7});
	});

	it("reads the hash and level of a level command as sysex_events.level_message writes it", _ {
		// level_message("rust", "warn") without the developer header and the terminator (test_sysex_events.py).
		const std::array<std::uint8_t, 8> data{0x03, 0x04, 0x67, 0x7B, 0x7E, 0x69, 0x01, 0x03};
		const auto command = deluge::debug::levelCommand(data);
		expect(command.has_value()).to_be_true();
		expect(command->first).to_equal(std::uint32_t{0x1d3fbde7});
		expect(command->second).to_equal(std::uint8_t{3});
	});

	it("takes no level from a short message or another subcommand", _ {
		const std::array<std::uint8_t, 7> shortMessage{0x03, 0x04, 0x67, 0x7B, 0x7E, 0x69, 0x01};
		expect(deluge::debug::levelCommand(shortMessage).has_value()).to_be_false();
		const std::array<std::uint8_t, 8> other{0x03, 0x00, 0x67, 0x7B, 0x7E, 0x69, 0x01, 0x03};
		expect(deluge::debug::levelCommand(other).has_value()).to_be_false();
	});
});
// clang-format on

DELUGE_SPEC(event_drain_spec, event_drain)
