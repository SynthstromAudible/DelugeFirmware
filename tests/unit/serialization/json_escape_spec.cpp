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

#include "serialization/json_escape.h"

#include <cstddef>
#include <string>
#include <string_view>

#include <cppspec.hpp>

namespace {
std::string escaped(std::string_view text) {
	std::string out;
	deluge::serialization::append_json_escaped(out, text);
	return out;
}
} // namespace

// clang-format off
describe json_escape("escaping text as a 7-bit JSON string body", ${
	it("leaves printable ASCII as it is", _ {
		expect(escaped("Hello, world! ~{}[]")).to_equal(std::string("Hello, world! ~{}[]"));
	});

	it("escapes the five as today", _ {
		expect(escaped("\"\\\n\r\t")).to_equal(std::string(R"(\"\\\n\r\t)"));
	});

	it("escapes other control characters as \\u00xx", _ {
		expect(escaped("\x01\x1f")).to_equal(std::string(R"(\u0001\u001f)"));
	});

	it("decodes UTF-8 to \\uXXXX, lowercase", _ {
		expect(escaped("Caf\xc3\xa9")).to_equal(std::string(R"(Caf\u00e9)"));
		expect(escaped("\xe2\x82\xac")).to_equal(std::string(R"(\u20ac)"));
	});

	it("writes a code point above U+FFFF as a surrogate pair", _ {
		expect(escaped("\xf0\x9f\x98\x80")).to_equal(std::string(R"(\ud83d\ude00)"));
	});

	it("writes \\ufffd for each byte of an invalid or truncated sequence", _ {
		expect(escaped("a\xe9z")).to_equal(std::string(R"(a\ufffdz)"));
		expect(escaped("\xe2\x82")).to_equal(std::string(R"(\ufffd\ufffd)"));
		expect(escaped("\xc0\xaf")).to_equal(std::string(R"(\ufffd\ufffd)")); // overlong
		expect(escaped("\xed\xa0\x80")).to_equal(std::string(R"(\ufffd\ufffd\ufffd)")); // a surrogate
	});

	it("writes only 7-bit bytes", _ {
		std::string all;
		for (int b = 1; b < 256; b++) {
			all += static_cast<char>(b);
		}
		const std::string out = escaped(all);
		size_t high = 0;
		for (const char c : out) {
			high += static_cast<unsigned char>(c) >= 0x80 ? 1 : 0;
		}
		expect(high).to_equal(size_t{0});
	});

	it("appends", _ {
		std::string out = "x";
		deluge::serialization::append_json_escaped(out, "\xc3\xa9");
		expect(out).to_equal(std::string(R"(x\u00e9)"));
	});
});
// clang-format on

CPPSPEC_SPEC(json_escape);
