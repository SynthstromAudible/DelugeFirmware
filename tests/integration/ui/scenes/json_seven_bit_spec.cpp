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

#include "storage/storage_manager.h"

#include "cppspec.hpp"

#include <array>
#include <cstddef>
#include <string>

#include "support/spec_main.h"

namespace {

/// What a memory-based JSON writer writes for one string attribute, seven-bit or not.
std::string written(const char* value, bool seven_bit) {
	static std::array<char, 1024> buffer{};
	JsonSerializer writer;
	writer.setMemoryBuffer(buffer.data(), buffer.size());
	writer.reset();
	if (seven_bit) {
		writer.setSevenBit();
	}
	writer.writeAttribute("name", value, false);
	return std::string{buffer.data(), static_cast<size_t>(writer.bytesWritten())};
}

} // namespace

// clang-format off
describe json_seven_bit("a JSON writer's seven-bit mode, for SysEx replies", ${
	it("escapes non-ASCII text in seven-bit mode", _ {
		expect(written("Caf\xc3\xa9", true)).to_equal(std::string(R"( "name": "Caf\u00e9")"));
	});

	it("keeps text as its bytes otherwise, as song files have it", _ {
		expect(written("Caf\xc3\xa9", false)).to_equal(std::string(" \"name\": \"Caf\xc3\xa9\""));
	});

	it("leaves seven-bit mode at reset", _ {
		static std::array<char, 1024> buffer{};
		JsonSerializer writer;
		writer.setMemoryBuffer(buffer.data(), buffer.size());
		writer.setSevenBit();
		writer.reset();
		writer.writeAttribute("name", "\xc3\xa9", false);
		expect(std::string(buffer.data(), static_cast<size_t>(writer.bytesWritten())))
		    .to_equal(std::string(" \"name\": \"\xc3\xa9\""));
	});
});
// clang-format on

DELUGE_SPEC(json_seven_bit_spec, json_seven_bit)
