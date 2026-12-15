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
#include "midi/protocol/group_protocol.h"
#include "midi/protocol/rpn.h"
#include "midi/ump.h"

#include <array>
#include <cppspec.hpp>
#include <cstdint>
#include <initializer_list>
#include <optional>
#include <span>
#include <utility>
#include <variant>
#include <vector>

using namespace deluge::midi;

namespace {

using Bytes = std::vector<uint8_t>;

/// @brief A SysEx7 packet's status nibble.
enum class Status : uint8_t { Complete = 0, Start = 1, Continue = 2, End = 3 };

/// @brief A type-0x3 packet on group 0 carrying @p bytes (at most six).
Ump chunk(Status status, std::initializer_list<uint8_t> bytes) {
	std::array<uint8_t, 6> b{};
	size_t i = 0;
	for (const uint8_t byte : bytes) {
		b[i++] = byte;
	}
	const auto count = static_cast<uint32_t>(bytes.size());
	return Ump{.words = {(0x3u << 28) | (uint32_t{std::to_underlying(status)} << 20) | (count << 16)
	                         | (uint32_t{b[0]} << 8) | b[1],
	                     (uint32_t{b[2]} << 24) | (uint32_t{b[3]} << 16) | (uint32_t{b[4]} << 8) | b[5]}};
}

Bytes bytes_of(std::span<const uint8_t> span) {
	return {span.begin(), span.end()};
}

/// @brief Each message's status and data bytes, in order.
Bytes wire_of(std::span<const Message> messages) {
	Bytes out;
	for (const Message& m : messages) {
		out.insert(out.end(), {m.status_byte(), m.data1, m.data2});
	}
	return out;
}

/// @brief The command @p received carries, or nothing.
std::optional<DelugeCommand> command_of(const std::optional<ReceivedSysex>& received) {
	if (received && std::holds_alternative<DelugeCommand>(received->request)) {
		return std::get<DelugeCommand>(received->request);
	}
	return std::nullopt;
}

/// @brief What feeding a registered parameter gave: whether either selecting CC completed one (it must not), and what
/// the data entry gave.
struct RpnSent {
	bool early = false;
	std::optional<Effects> effects;
};

/// @brief Feeds the CCs selecting RPN @p number on @p channel and its data entry @p value, recording each release as
/// (channel, note, the lower zone's last member at the time).
RpnSent send_rpn(GroupProtocol& protocol, uint8_t channel, uint16_t number, uint8_t value,
                 std::vector<std::array<uint8_t, 3>>& released) {
	const auto release = [&](uint8_t ch, uint8_t note) {
		released.push_back({ch, note, protocol.zones(Direction::In).lower_last_member()});
	};
	const std::optional<Effects> msb =
	    protocol.control_change(Message::control_change(channel, 101, static_cast<uint8_t>(number >> 7)), release);
	const std::optional<Effects> lsb =
	    protocol.control_change(Message::control_change(channel, 100, static_cast<uint8_t>(number & 0x7F)), release);
	return {.early = msb.has_value() || lsb.has_value(),
	        .effects = protocol.control_change(Message::control_change(channel, 6, value), release)};
}

} // namespace

// clang-format off
describe group_protocol("deluge::midi::GroupProtocol", $ {
	it("reassembles a SysEx over several packets and routes it once", _ {
		GroupProtocol protocol;
		expect(protocol.receive_sysex(chunk(Status::Start, {0x00, 0x21, 0x7B, 0x01, 0x03, 0x0A})).has_value())
		    .to_be_false();
		const std::optional<ReceivedSysex> received = protocol.receive_sysex(chunk(Status::End, {0x0B}));
		expect(received.has_value()).to_be_true();
		if (received) {
			expect(bytes_of(received->message)).to_equal(Bytes{0xF0, 0x00, 0x21, 0x7B, 0x01, 0x03, 0x0A, 0x0B, 0xF7});
		}
		const std::optional<DelugeCommand> command = command_of(received);
		expect(command.has_value()).to_be_true();
		if (command) {
			expect(command->id).to_equal(SysexId::Deluge);
			expect(command->command).to_equal(uint8_t{0x03});
		}
		expect(protocol.reply_id()).to_equal(SysexId::Deluge);
	});

	it("replies under the developer ID once a command comes under it, an identity request changing nothing", _ {
		GroupProtocol protocol;
		const std::optional<DelugeCommand> command = command_of(protocol.receive_sysex(chunk(Status::Complete, {0x7D, 0x00, 0x2A})));
		expect(command.has_value()).to_be_true();
		if (command) {
			expect(command->id).to_equal(SysexId::Developer);
			expect(command->command).to_equal(uint8_t{0x00});
		}
		expect(protocol.reply_id()).to_equal(SysexId::Developer);
		const Bytes pong{0xF0, 0x00, 0x21, 0x7B, 0x01, 0x7F, 0x2A, 0xF7};
		const SysexParts parts = protocol.reply_header(pong);
		expect(bytes_of(parts.head)).to_equal(Bytes{0xF0, 0x7D});
		expect(bytes_of(parts.tail)).to_equal(Bytes{0x7F, 0x2A, 0xF7});

		const std::optional<ReceivedSysex> identity = protocol.receive_sysex(chunk(Status::Complete, {0x7E, 0x7F, 0x06, 0x01}));
		expect(identity.has_value()).to_be_true();
		if (identity) {
			expect(std::holds_alternative<IdentityRequest>(identity->request)).to_be_true();
		}
		expect(protocol.reply_id()).to_equal(SysexId::Developer);
	});

	it("gives nothing for another manufacturer's SysEx", _ {
		GroupProtocol protocol;
		expect(protocol.receive_sysex(chunk(Status::Complete, {0x41, 0x10, 0x42})).has_value()).to_be_false();
	});

	it("drops a SysEx it was told to forget", _ {
		GroupProtocol protocol;
		expect(protocol.receive_sysex(chunk(Status::Start, {0x00, 0x21, 0x7B})).has_value()).to_be_false();
		protocol.forget_sysex();
		expect(protocol.receive_sysex(chunk(Status::End, {0x01, 0x00})).has_value()).to_be_false();
	});

	it("releases the notes held on the channels an MPE configuration moves, under the old zones, then applies it", _ {
		GroupProtocol protocol;
		(void)protocol.set_zones(Direction::In, 3, 15);
		protocol.note(Message::note_on(1, 60, 100));
		protocol.note(Message::note_on(2, 61, 100));
		protocol.note(Message::note_on(3, 62, 100));
		std::vector<std::array<uint8_t, 3>> released;
		const RpnSent sent = send_rpn(protocol, 0, kRpnMpeConfiguration, 1, released);
		expect(sent.early).to_be_false();
		const std::optional<Effects>& effects = sent.effects;
		expect(released).to_equal(std::vector<std::array<uint8_t, 3>>{{2, 61, 3}, {3, 62, 3}});
		expect(effects.has_value()).to_be_true();
		if (effects) {
			expect(effects->configured).to_be_true();
		}
		expect(protocol.zones(Direction::In).lower_last_member()).to_equal(uint8_t{1});
		expect(protocol.held(1, 60)).to_be_true();
		expect(protocol.held(2, 61)).to_be_false();
	});

	it("reports a bend range change and releases nothing", _ {
		GroupProtocol protocol;
		(void)protocol.set_zones(Direction::In, 7, 15);
		protocol.note(Message::note_on(2, 61, 100));
		std::vector<std::array<uint8_t, 3>> released;
		const RpnSent sent = send_rpn(protocol, 0, kRpnPitchBendSensitivity, 12, released);
		expect(sent.early).to_be_false();
		const std::optional<Effects>& effects = sent.effects;
		expect(released.size()).to_equal(size_t{0});
		expect(effects.has_value()).to_be_true();
		if (effects) {
			expect(effects->bend_ranges.size()).to_equal(size_t{1});
			expect(effects->bend_ranges[0].semitones).to_equal(uint8_t{12});
			expect(effects->configured).to_be_false();
		}
	});

	it("gives nothing for a CC that completes no registered parameter", _ {
		GroupProtocol protocol;
		size_t releases = 0;
		const std::optional<Effects> effects =
		    protocol.control_change(Message::control_change(0, 7, 100), [&](uint8_t, uint8_t) { releases++; });
		expect(effects.has_value()).to_be_false();
		expect(releases).to_equal(size_t{0});
	});

	it("forgets its held notes", _ {
		GroupProtocol protocol;
		protocol.note(Message::note_on(4, 64, 100));
		expect(protocol.held(4, 64)).to_be_true();
		protocol.forget_held();
		expect(protocol.held(4, 64)).to_be_false();
	});

	it("announces the output zones that are on, lower first, and keeps the directions apart", _ {
		GroupProtocol protocol;
		(void)protocol.set_zones(Direction::Out, 5, 10);
		std::vector<Message> sent;
		protocol.announce_output_zones([&](const Message& m) { sent.push_back(m); });
		std::vector<Message> want;
		for (const Message& m : rpn_messages(0, kRpnMpeConfiguration, 5)) {
			want.push_back(m);
		}
		for (const Message& m : rpn_messages(15, kRpnMpeConfiguration, 5)) {
			want.push_back(m);
		}
		expect(wire_of(sent)).to_equal(wire_of(want));
		expect(protocol.zones(Direction::In).lower_last_member()).to_equal(uint8_t{0});
		expect(protocol.zones(Direction::In).upper_last_member()).to_equal(uint8_t{15});

		(void)protocol.set_zones(Direction::Out, 0, 15);
		sent.clear();
		protocol.announce_output_zones([&](const Message& m) { sent.push_back(m); });
		expect(sent.size()).to_equal(size_t{0});
	});

	it("starts from a configuration", _ {
		ExpressionConfig config;
		(void)config.set_zones(Direction::In, 3, 12);
		config.expression(Direction::In).set_zone_bend_range(Zone::Lower, BendRangeKind::Member, 24);
		(void)config.set_zones(Direction::Out, 6, 15);
		GroupProtocol protocol;
		(void)protocol.configure(config);
		expect(protocol.zones(Direction::In).lower_last_member()).to_equal(uint8_t{3});
		expect(protocol.zones(Direction::In).upper_last_member()).to_equal(uint8_t{12});
		expect(protocol.zones(Direction::Out).lower_last_member()).to_equal(uint8_t{6});
		expect(protocol.expression(Direction::In).zone_bend_range(Zone::Lower, BendRangeKind::Member))
		    .to_equal(uint8_t{24});
	});

	it("reports the channels a configuration moves", _ {
		GroupProtocol protocol;
		(void)protocol.set_zones(Direction::In, 3, 15);
		const ExpressionConfig plain;
		const Effects effects = protocol.configure(plain);
		expect(effects.zones_changed).to_be_true();
		expect(static_cast<int>((effects.moved >> 2) & 1)).to_equal(1);
	});

	it("keeps each channel's last expression values", _ {
		GroupProtocol protocol;
		using Values = std::array<int16_t, GroupProtocol::kExpressionDimensions>;
		expect(protocol.expression_values(4)).to_equal(Values{0, 0, 0});
		protocol.set_expression_value(4, 0, -8192);
		protocol.set_expression_value(4, 2, 30000);
		expect(protocol.expression_values(4)).to_equal(Values{-8192, 0, 30000});
		expect(protocol.expression_values(5)).to_equal(Values{0, 0, 0});
		protocol.forget_held();
		expect(protocol.expression_values(4)).to_equal(Values{-8192, 0, 30000});
	});
});
// clang-format on

CPPSPEC_SPEC(group_protocol);
