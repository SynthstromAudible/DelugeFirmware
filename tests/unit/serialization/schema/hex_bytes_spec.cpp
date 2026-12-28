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

#include "serialization/schema/descriptor.h"
#include "serialization/schema/hex_bytes.h"

#include "serialization/schema/fields.h"
#include "serialization/schema/report.h"
#include "serialization/schema/value_codec.h"
import deluge.serialization.value;
#include "support/printers/schema_report_printer.h"
#include "support/printers/value_printer.h"

#include <array>
#include <cstdint>

#include <cppspec.hpp>

namespace {

namespace sch = deluge::serialization::schema;
using deluge::serialization::Value;

struct Bytes {
	std::array<int8_t, 3> signed_bytes{};
	std::array<uint8_t, 2> unsigned_bytes{};
	bool operator==(const Bytes&) const = default;
};

inline constexpr std::array kFields{
    sch::scalar_with<&Bytes::signed_bytes>("s", sch::kHexBytes<std::array<int8_t, 3>>, sch::kHexBytesRule<3>),
    sch::scalar_with<&Bytes::unsigned_bytes>("u", sch::kHexBytes<std::array<uint8_t, 2>>, sch::kHexBytesRule<2>)};
inline constexpr sch::RecordDesc kDesc = sch::closed_record<kFields>("bytes");
inline constexpr sch::Schema<Bytes> kSchema{&kDesc};

const Bytes kBytes{.signed_bytes = {0x00, 0x7f, -1}, .unsigned_bytes = {0xab, 0x01}};

} // namespace

// clang-format off
describe hex_bytes("byte arrays as hex text", ${
	it("writes two upper-case digits a byte", _ {
		const Value written = sch::encode(kSchema, kBytes);
		expect(*written.find("s")).to_equal(Value::make_text("007FFF"));
		expect(*written.find("u")).to_equal(Value::make_text("AB01"));
	});

	it("reads its own text back", _ {
		const auto read = sch::decode(kSchema, sch::encode(kSchema, kBytes));
		expect(read).to_have_value();
		expect(read->value).to_equal(kBytes);
	});

	it("refuses text of another length", _ {
		Value document = sch::encode(kSchema, kBytes);
		document.set("s", Value::make_text("007"));
		const auto read = sch::decode(kSchema, document);
		expect(read).not_().to_have_value();
		expect(read.error()).to_equal(sch::LoadError{sch::LoadError::Kind::WrongType, "s"});
	});
});
// clang-format on

CPPSPEC_SPEC(hex_bytes)
