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

#include "midi/protocol/mpe_zones.h"

#include <cstdint>
#include <optional>

#include <cppspec.hpp>

using namespace deluge::midi;

namespace {

/// @brief A channel's owner as a number the spec library prints: 0 none, 1 lower, 2 upper.
int32_t owner(const MpeZones& zones, uint8_t channel) {
	const auto zone = zones.zone_of(channel);
	return !zone ? 0 : (*zone == Zone::Lower ? 1 : 2);
}

/// @brief The channels @p first to @p last as a mask.
uint16_t channels(uint8_t first, uint8_t last) {
	uint16_t mask = 0;
	for (uint8_t c = first; c <= last; c++) {
		mask |= uint16_t(1u << c);
	}
	return mask;
}

MpeZones lower(uint8_t members) {
	MpeZones zones;
	(void)zones.set(Zone::Lower, members);
	return zones;
}

} // namespace

// clang-format off
describe mpe_zones("deluge::midi::MpeZones", $ {
	it("starts with both zones off and no channel in a zone", _ {
		const MpeZones zones;
		expect(zones.is_on(Zone::Lower)).to_equal(false);
		expect(zones.is_on(Zone::Upper)).to_equal(false);
		expect(zones.lower_last_member()).to_equal(uint8_t{0});
		expect(zones.upper_last_member()).to_equal(uint8_t{15});
		for (uint8_t c = 0; c < 16; c++) {
			expect(owner(zones, c)).to_equal(0);
			expect(zones.is_master(c)).to_equal(false);
		}
	});

	it("puts channels 0 to 7 in a lower zone of 7 members, 0 its master", _ {
		const auto zones = lower(7);
		for (uint8_t c = 0; c < 16; c++) {
			expect(owner(zones, c)).to_equal(c <= 7 ? 1 : 0);
			expect(zones.is_in_a_zone(c)).to_equal(c <= 7);
		}
		expect(zones.is_master(0)).to_equal(true);
		expect(zones.is_master(1)).to_equal(false);
		expect(zones.members(Zone::Lower)).to_equal(uint8_t{7});
	});

	it("puts channels 10 to 15 in an upper zone of 5 members, 15 its master", _ {
		MpeZones zones;
		(void)zones.set(Zone::Upper, 5);
		expect(zones.upper_last_member()).to_equal(uint8_t{10});
		for (uint8_t c = 0; c < 16; c++) {
			expect(owner(zones, c)).to_equal(c >= 10 ? 2 : 0);
		}
		expect(zones.is_master(15)).to_equal(true);
		expect(zones.is_master(14)).to_equal(false);
	});

	it("turns the upper zone off when the lower zone reaches channel 14", _ {
		MpeZones zones;
		(void)zones.set(Zone::Upper, 1);
		(void)zones.set(Zone::Lower, 14);
		expect(zones.is_on(Zone::Upper)).to_equal(false);
	});

	it("moves the upper zone up past a lower zone that overlaps it", _ {
		MpeZones zones;
		(void)zones.set(Zone::Upper, 5); // upper last member 10
		(void)zones.set(Zone::Lower, 12);
		expect(zones.upper_last_member()).to_equal(uint8_t{13});
	});

	it("leaves an upper zone the lower zone does not reach", _ {
		MpeZones zones;
		(void)zones.set(Zone::Upper, 5);
		(void)zones.set(Zone::Lower, 4);
		expect(zones.upper_last_member()).to_equal(uint8_t{10});
	});

	it("turns the lower zone off when the upper zone reaches channel 1", _ {
		auto zones = lower(3);
		(void)zones.set(Zone::Upper, 14); // upper last member 1
		expect(zones.is_on(Zone::Lower)).to_equal(false);
	});

	it("moves the lower zone down below an upper zone that overlaps it", _ {
		auto zones = lower(9);
		(void)zones.set(Zone::Upper, 10); // upper last member 5
		expect(zones.lower_last_member()).to_equal(uint8_t{4});
	});

	it("moves channels 4 to 7 when a lower zone of 7 shrinks to 3", _ {
		auto zones = lower(7);
		expect(zones.set(Zone::Lower, 3)).to_equal(channels(4, 7));
	});

	it("moves channels 0 to 7 when a lower zone of 7 turns off", _ {
		auto zones = lower(7);
		expect(zones.set(Zone::Lower, 0)).to_equal(channels(0, 7));
	});

	it("moves channels 0 to 5 when a lower zone turns on with 5 members", _ {
		MpeZones zones;
		expect(zones.set(Zone::Lower, 5)).to_equal(channels(0, 5));
	});

	it("moves channels 4 to 9 when a lower zone of 3 grows to 9", _ {
		auto zones = lower(3);
		expect(zones.set(Zone::Lower, 9)).to_equal(channels(4, 9));
	});

	it("moves the joined, the overlapped and the turned-off channels when a lower zone grows over the upper", _ {
		auto zones = lower(7);
		(void)zones.set(Zone::Upper, 5); // upper last member 10: channels 10 to 15
		// Lower grows to 12: 8-9 join lower, 10-12 go from upper to lower, upper moves to last member 13 (13-15).
		expect(zones.set(Zone::Lower, 12)).to_equal(channels(8, 12));
		expect(zones.upper_last_member()).to_equal(uint8_t{13});
	});

	it("moves the whole upper zone when the lower zone turns it off", _ {
		auto zones = lower(7);
		(void)zones.set(Zone::Upper, 5);
		expect(zones.set(Zone::Lower, 14)).to_equal(channels(8, 15));
	});

	it("counts only channels 1 to 14 in a zone as members, never a master", _ {
		auto zones = lower(7);
		(void)zones.set(Zone::Upper, 3); // upper last member 12
		for (uint8_t c = 0; c < 16; c++) {
			expect(zones.is_member(c)).to_equal(c >= 1 && c <= 14 && (c <= 7 || c >= 12));
		}
		expect(MpeZones{}.is_member(0)).to_equal(false);
		expect(MpeZones{}.is_member(15)).to_equal(false);
	});

	it("moves the zone it sets, not the other, when it yields", _ {
		MpeZones zones;
		(void)zones.set(Zone::Upper, 5);                          // upper last member 10
		expect(zones.set_yielding(Zone::Lower, 12)).to_equal(channels(0, 9)); // lower stops below the upper zone
		expect(zones.lower_last_member()).to_equal(uint8_t{9});
		expect(zones.upper_last_member()).to_equal(uint8_t{10});
		auto other = lower(9);
		(void)other.set_yielding(Zone::Upper, 10);                // upper last member 5 yields to the lower zone
		expect(other.upper_last_member()).to_equal(uint8_t{10});
		expect(other.lower_last_member()).to_equal(uint8_t{9});
	});

	it("takes both last members as given, moving neither zone", _ {
		const auto zones = MpeZones::with_last_members(10, 3); // overlapping: the lower zone is read first
		expect(zones.lower_last_member()).to_equal(uint8_t{10});
		expect(zones.upper_last_member()).to_equal(uint8_t{3});
		expect(owner(zones, 2)).to_equal(1);
		expect(owner(zones, 12)).to_equal(2);
	});

	it("moves nothing when a zone is set to what it already is", _ {
		auto zones = lower(7);
		expect(zones.set(Zone::Lower, 7)).to_equal(uint16_t{0});
	});
});
// clang-format on

CPPSPEC_SPEC(mpe_zones);
