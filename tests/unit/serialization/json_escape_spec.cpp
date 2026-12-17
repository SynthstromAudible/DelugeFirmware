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

using deluge::serialization::json_escaped;

// clang-format off
describe json_escape("escaping text as a 7-bit JSON string body", ${
	it("leaves printable ASCII as it is", _ {
		expect(json_escaped("Hello, world! ~{}[]")).to_equal(std::string("Hello, world! ~{}[]"));
	});

	it("escapes the five as today", _ {
		expect(json_escaped("\"\\\n\r\t")).to_equal(std::string(R"(\"\\\n\r\t)"));
	});

	it("escapes other control characters as \\u00xx", _ {
		expect(json_escaped("\x01\x1f")).to_equal(std::string(R"(\u0001\u001f)"));
	});

	it("decodes UTF-8 to \\uXXXX, lowercase", _ {
		expect(json_escaped("Caf\xc3\xa9")).to_equal(std::string(R"(Caf\u00e9)"));
		expect(json_escaped("\xe2\x82\xac")).to_equal(std::string(R"(\u20ac)"));
	});

	it("writes a code point above U+FFFF as a surrogate pair", _ {
		expect(json_escaped("\xf0\x9f\x98\x80")).to_equal(std::string(R"(\ud83d\ude00)"));
	});

	it("writes \\ufffd for each byte of an invalid or truncated sequence", _ {
		expect(json_escaped("a\xe9z")).to_equal(std::string(R"(a\ufffdz)"));
		expect(json_escaped("\xe2\x82")).to_equal(std::string(R"(\ufffd\ufffd)"));
		expect(json_escaped("\xc0\xaf")).to_equal(std::string(R"(\ufffd\ufffd)")); // overlong
		expect(json_escaped("\xed\xa0\x80")).to_equal(std::string(R"(\ufffd\ufffd\ufffd)")); // a surrogate
	});

	it("writes only 7-bit bytes", _ {
		std::string all;
		for (int b = 1; b < 256; b++) {
			all += static_cast<char>(b);
		}
		const std::string out = json_escaped(all);
		size_t high = 0;
		for (const char c : out) {
			high += static_cast<unsigned char>(c) >= 0x80 ? 1 : 0;
		}
		expect(high).to_equal(size_t{0});
	});

	it("returns the escaped text", _ {
		expect(json_escaped("a\"b\n\x01")).to_equal(std::string(R"(a\"b\n\u0001)"));
		expect(json_escaped("\xc3\xa9")).to_equal(std::string(R"(\u00e9)"));
	});
});
// clang-format on

CPPSPEC_SPEC(json_escape);
