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
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <cppspec.hpp>

using namespace deluge::midi;

namespace {

/// @brief The UMP layout vectors deluge-sdk's deluge_midi passes too (its crates/deluge-midi/tests/ump_vectors.rs).
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wc23-extensions"
constexpr char kVectors[] = {
#embed "../../fixtures/midi/ump_vectors.txt"
    , '\0'};
#pragma clang diagnostic pop

/// @brief A line's fields, its comment dropped.
std::vector<std::string_view> fields_of(std::string_view line) {
	line = line.substr(0, line.find('#'));
	std::vector<std::string_view> fields;
	while (!line.empty()) {
		const size_t start = line.find_first_not_of(" \t\r");
		if (start == std::string_view::npos) {
			break;
		}
		line.remove_prefix(start);
		const size_t end = line.find_first_of(" \t\r");
		fields.push_back(line.substr(0, end));
		line.remove_prefix(end == std::string_view::npos ? line.size() : end);
	}
	return fields;
}

/// @brief A hex field's value.
uint32_t hex(std::string_view field) {
	uint32_t value = 0;
	std::from_chars(field.data(), field.data() + field.size(), value, 16);
	return value;
}

uint8_t byte(std::string_view field) {
	return static_cast<uint8_t>(hex(field));
}

/// @brief Every vector's line, its fields split on whitespace.
std::vector<std::vector<std::string_view>> vectors() {
	std::vector<std::vector<std::string_view>> lines;
	std::string_view text{kVectors};
	while (!text.empty()) {
		const size_t end = text.find('\n');
		std::vector<std::string_view> fields = fields_of(text.substr(0, end));
		if (!fields.empty()) {
			lines.push_back(std::move(fields));
		}
		text.remove_prefix(end == std::string_view::npos ? text.size() : end + 1);
	}
	return lines;
}

} // namespace

// clang-format off
describe ump("deluge::midi::Ump and its MIDI 1.0 conversions", $ {
	it("reads a packet's type, group and size", _ {
		const Ump ump{.words = {0x23953C64u}};
		expect(ump.type()).to_equal(UmpType::Midi1ChannelVoice);
		expect(ump.group()).to_equal(3);
		expect(ump.size()).to_equal(size_t{1});
	});

	it("holds every shared layout vector", _ {
		size_t checked = 0;
		for (const std::vector<std::string_view>& f : vectors()) {
			if (f.size() == 8 && f[0] == "to" && f[6] == "=>") {
				const Message m{.kind = Kind{byte(f[1])}, .channel = byte(f[2]), .data1 = byte(f[3]), .data2 = byte(f[4])};
				const std::optional<Ump> got = to_ump(m, byte(f[5]));
				const std::optional<uint32_t> word = got ? std::optional{got->words[0]} : std::nullopt;
				const std::optional<uint32_t> want = f[7] == "none" ? std::nullopt : std::optional{hex(f[7])};
				expect(word).to_equal(want);
			}
			else if (f.size() == 4 && f[0] == "from" && f[2] == "=>" && f[3] == "none") {
				expect(from_ump(Ump{.words = {hex(f[1])}})).to_equal(std::optional<Message>{});
			}
			else if (f.size() == 6 && f[0] == "from" && f[2] == "=>") {
				expect(from_ump(Ump{.words = {hex(f[1])}}))
				    .to_equal(std::optional{Message::from_status(byte(f[3]), byte(f[4]), byte(f[5]))});
			}
			else {
				expect(std::string{f[0]}).to_equal(std::string{"a known vector"});
			}
			checked++;
		}
		expect(checked).to_be_greater_than(size_t{60});
	});

	it("sizes each packet by its type", _ {
		constexpr std::array<size_t, 16> kSizes{1, 1, 1, 2, 2, 4, 1, 1, 2, 2, 2, 3, 3, 4, 4, 4};
		for (uint32_t t = 0; t < 16; t++) {
			expect(Ump{.words = {t << 28}}.size()).to_equal(kSizes[t]);
		}
	});
});

CPPSPEC_SPEC(ump);
