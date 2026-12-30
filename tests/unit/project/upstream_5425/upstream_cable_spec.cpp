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

/// @file
/// @brief #5425's cables as the cable decoder reads them: a layered amount makes its cable whatever its value, an
/// absent route makes none but keeps the cables controlling its depth, and a cable past the limit is dropped before
/// its amount is read (ported from #5425's tests/unit/parameters/dropped_cable_read_tests.cpp).

#include "instruments/classic/cable_codec.h"
#include "instruments/classic/cables.h"
#include "serialization/parse_xml.h"
#include "serialization/tree.h"

#include <array>
#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

#include <cppspec.hpp>

import deluge.instruments.classic.params;
import deluge.serialization.value;

using namespace deluge::instruments::classic;
using deluge::serialization::Value;

namespace {

/// A cable from @p source to @p destination with @p amount (an attribute and its value) and @p children.
std::string cable(std::string_view source, std::string_view destination, std::string_view amount,
                  std::string_view children = {}) {
	std::string xml = R"(<patchCable source=")" + std::string{source} + R"(" destination=")" + std::string{destination}
	                  + R"(" )" + std::string{amount};
	return children.empty() ? xml + " />" : xml + ">" + std::string{children} + "</patchCable>";
}

/// A cable controlling its route's depth, from @p source with @p amount.
std::string depth_cable(std::string_view source, std::string_view amount) {
	return R"(<depthControlledBy><patchCable source=")" + std::string{source} + R"(" )" + std::string{amount}
	       + " /></depthControlledBy>";
}

/// The cables @p cables_xml decodes to, counting in @p tests each amount the decoder tests (a legacy amount holds
/// something unless it is 0).
std::vector<CableState> decoded(const std::string& cables_xml, int& tests) {
	static Value doc = Value::make_map();
	doc = *deluge::serialization::parse_xml("<patchCables>" + cables_xml + "</patchCables>");
	return decode_cables(*doc.find("patchCables"), [&tests](const Value& amount) {
		tests++;
		return deluge::serialization::hex_of(&amount).value_or(0) != 0;
	});
}

/// @p count cables, each from a distinct source and destination pair, with a legacy nonzero amount.
std::string full_cables(std::size_t count) {
	static constexpr std::array<std::string_view, 8> kSources{"lfo1",     "lfo2", "envelope1", "envelope2",
	                                                          "velocity", "note", "random",    "aftertouch"};
	static constexpr std::array<std::string_view, 6> kDestinations{"volume",       "pan",          "pitch",
	                                                               "lpfFrequency", "lpfResonance", "hpfFrequency"};
	std::string xml;
	for (std::size_t i = 0; i < count; i++) {
		xml += cable(kSources[i % kSources.size()], kDestinations[i / kSources.size()], R"(amount="0x20000000")");
	}
	return xml;
}

} // namespace

// clang-format off
describe upstream_cable("#5425's cables, as the cable decoder reads them", ${
	it("makes a cable of a layered amount, even at clip value 0", _ {
		int tests = 0;
		const std::vector<CableState> cables = decoded(cable("lfo1", "pitch", R"(amountLayered="1:00000000")"), tests);
		expect(cables.size()).to_equal(std::size_t{1});
		if (cables.size() == 1) {
			expect(cables[0].destination.value).to_equal(params::kPitch.value);
			expect(cables[0].amount).not_().to_be_null();
		}
	});

	it("makes a depth cable of a layered amount, even at clip value 0", _ {
		int tests = 0;
		const std::vector<CableState> cables = decoded(
		    cable("envelope2", "lpfFrequency", R"(amountLayered="1:20000000")",
		          depth_cable("aftertouch", R"(amountLayered="1:00000000")")),
		    tests);
		expect(cables.size()).to_equal(std::size_t{2});
	});

	it("makes no cable of an absent route and keeps the cables controlling its depth", _ {
		int tests = 0;
		const std::vector<CableState> cables = decoded(
		    cable("envelope2", "lpfFrequency", R"(absent="1")", depth_cable("aftertouch", R"(amountLayered="1:30000000")")),
		    tests);
		expect(cables.size()).to_equal(std::size_t{1});
		if (cables.size() == 1) {
			expect(cables[0].source).to_equal(PatchSource::Aftertouch);
			expect(cables[0].destination.value)
			    .to_equal(cable_depth_id(PatchSource::Envelope1, params::kLpfFrequency)->value);
		}
	});

	// ACablePastTheLimitIsDroppedUnread
	it("drops a cable past the limit before testing its amount", _ {
		int tests = 0;
		const std::vector<CableState> cables =
		    decoded(full_cables(kMaxCables) + cable("note", "hpfFrequency", R"(amount="0x20000000")"), tests);
		expect(cables.size()).to_equal(kMaxCables);
		expect(tests).to_equal(static_cast<int>(kMaxCables));
	});

	// ADepthCableWithoutRoomIsDroppedUnread
	it("drops a depth cable with no room before testing its amount, and keeps its route", _ {
		int tests = 0;
		const std::vector<CableState> cables = decoded(
		    full_cables(kMaxCables - 1)
		        + cable("note", "hpfFrequency", R"(amount="0x20000000")", depth_cable("lfo1", R"(amount="0x20000000")")),
		    tests);
		expect(cables.size()).to_equal(kMaxCables);
		expect(tests).to_equal(static_cast<int>(kMaxCables));
		if (!cables.empty()) {
			expect(cables.back().destination.value).to_equal(params::kHpfFrequency.value);
		}
	});
});
// clang-format on

CPPSPEC_SPEC(upstream_cable)
