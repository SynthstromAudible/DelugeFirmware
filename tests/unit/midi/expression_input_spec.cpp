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

#include "midi/protocol/expression_input.h"
#include "midi/protocol/mpe_zones.h"
#include "midi/protocol/rpn.h"

#include <cstddef>
#include <cstdint>

#include <cppspec.hpp>

using namespace deluge::midi;

namespace {

Rpn bend(uint8_t channel, uint8_t semitones) {
	return Rpn::from_msb(channel, kRpnPitchBendSensitivity, semitones);
}
Rpn mcm(uint8_t channel, uint8_t members) {
	return Rpn::from_msb(channel, kRpnMpeConfiguration, members);
}

/// @brief A range change as one printable number: zone (0 none, 1 lower, 2 upper) * 1000 + kind (member 100) +
/// semitones.
int32_t code(const BendRangeChange& change) {
	const int32_t zone = !change.zone ? 0 : (*change.zone == Zone::Lower ? 1 : 2);
	return zone * 1000 + (change.kind == BendRangeKind::Member ? 100 : 0) + change.semitones;
}

ExpressionInput with_lower(uint8_t members) {
	ExpressionInput input;
	(void)input.set_zone(Zone::Lower, members);
	return input;
}

} // namespace

// clang-format off
describe expression_input("deluge::midi::ExpressionInput", $ {
	it("starts with the MPE default ranges and no channel range", _ {
		const ExpressionInput input;
		expect(input.zone_bend_range(Zone::Lower, BendRangeKind::Main)).to_equal(uint8_t{2});
		expect(input.zone_bend_range(Zone::Lower, BendRangeKind::Member)).to_equal(uint8_t{48});
		expect(input.zone_bend_range(Zone::Upper, BendRangeKind::Main)).to_equal(uint8_t{2});
		expect(input.zone_bend_range(Zone::Upper, BendRangeKind::Member)).to_equal(uint8_t{48});
		expect(input.channel_bend_range(5)).to_equal(uint8_t{0});
	});

	it("sets the zone's main range from a bend sensitivity on its master channel", _ {
		auto input = with_lower(7);
		const auto effects = input.apply(bend(0, 12));
		expect(effects.bend_ranges.size()).to_equal(size_t{1});
		expect(code(effects.bend_ranges[0])).to_equal(1012);
		expect(input.zone_bend_range(Zone::Lower, BendRangeKind::Main)).to_equal(uint8_t{12});
		expect(effects.zones_changed).to_equal(false);
	});

	it("sets the zone's member range from a bend sensitivity on a member channel", _ {
		auto input = with_lower(7);
		const auto effects = input.apply(bend(3, 12));
		expect(effects.bend_ranges.size()).to_equal(size_t{1});
		expect(code(effects.bend_ranges[0])).to_equal(1112);
		expect(input.zone_bend_range(Zone::Lower, BendRangeKind::Member)).to_equal(uint8_t{12});
	});

	it("sets a channel's own range from a bend sensitivity outside any zone", _ {
		auto input = with_lower(7);
		const auto effects = input.apply(bend(9, 12));
		expect(effects.bend_ranges.size()).to_equal(size_t{1});
		expect(code(effects.bend_ranges[0])).to_equal(12);
		expect(effects.bend_ranges[0].channel).to_equal(uint8_t{9});
		expect(input.channel_bend_range(9)).to_equal(uint8_t{12});
	});

	it("switches the lower zone on from an MPE configuration on channel 0", _ {
		ExpressionInput input;
		const auto effects = input.apply(mcm(0, 5));
		expect(input.zones().lower_last_member()).to_equal(uint8_t{5});
		expect(effects.zones_changed).to_equal(true);
		expect(effects.moved).to_equal(uint16_t{0x003F});
	});

	it("switches the upper zone on from an MPE configuration on channel 15", _ {
		ExpressionInput input;
		(void)input.apply(mcm(15, 5));
		expect(input.zones().upper_last_member()).to_equal(uint8_t{10});
	});

	it("ignores an MPE configuration on a channel that is not a master channel", _ {
		auto input = with_lower(7);
		const auto effects = input.apply(mcm(3, 2));
		expect(input.zones().lower_last_member()).to_equal(uint8_t{7});
		expect(effects.zones_changed).to_equal(false);
		expect(effects.moved).to_equal(uint16_t{0});
		expect(effects.bend_ranges.size()).to_equal(size_t{0});
	});

	it("ignores an MPE configuration of 16 members or more", _ {
		auto input = with_lower(7);
		const auto effects = input.apply(mcm(0, 16));
		expect(input.zones().lower_last_member()).to_equal(uint8_t{7});
		expect(effects.zones_changed).to_equal(false);
	});

	it("resets the configured zone's ranges to 2 and 48 and reports both", _ {
		auto input = with_lower(7);
		(void)input.apply(bend(0, 12));
		(void)input.apply(bend(3, 24));
		const auto effects = input.apply(mcm(0, 4));
		expect(input.zone_bend_range(Zone::Lower, BendRangeKind::Main)).to_equal(uint8_t{2});
		expect(input.zone_bend_range(Zone::Lower, BendRangeKind::Member)).to_equal(uint8_t{48});
		expect(effects.bend_ranges.size()).to_equal(size_t{2});
		expect(code(effects.bend_ranges[0])).to_equal(1002);
		expect(code(effects.bend_ranges[1])).to_equal(1148);
	});

	it("resets no range when an MPE configuration turns the zone off", _ {
		auto input = with_lower(7);
		(void)input.apply(bend(0, 12));
		const auto effects = input.apply(mcm(0, 0));
		expect(effects.bend_ranges.size()).to_equal(size_t{0});
		expect(input.zone_bend_range(Zone::Lower, BendRangeKind::Main)).to_equal(uint8_t{12});
		expect(input.zones().is_on(Zone::Lower)).to_equal(false);
	});

	it("sets a zone yielding to the other through set_zone_yielding, resetting no range", _ {
		ExpressionInput input;
		(void)input.set_zone(Zone::Upper, 5);
		const auto effects = input.set_zone_yielding(Zone::Lower, 12);
		expect(input.zones().lower_last_member()).to_equal(uint8_t{9});
		expect(effects.zones_changed).to_equal(true);
		expect(effects.bend_ranges.size()).to_equal(size_t{0});
	});

	it("previews the same effects it applies, and changes nothing", _ {
		auto input = with_lower(7);
		(void)input.apply(bend(0, 12));
		const auto preview = input.preview(mcm(0, 3));
		expect(input.zones().lower_last_member()).to_equal(uint8_t{7});
		expect(input.zone_bend_range(Zone::Lower, BendRangeKind::Main)).to_equal(uint8_t{12});
		const auto applied = input.apply(mcm(0, 3));
		expect(preview.moved).to_equal(applied.moved);
		expect(preview.zones_changed).to_equal(applied.zones_changed);
		expect(preview.bend_ranges.size()).to_equal(applied.bend_ranges.size());
	});

	it("moves zones without resetting ranges through set_zone", _ {
		auto input = with_lower(7);
		(void)input.apply(bend(0, 12));
		const auto effects = input.set_zone(Zone::Lower, 3);
		expect(effects.moved).to_equal(uint16_t{0x00F0});
		expect(effects.bend_ranges.size()).to_equal(size_t{0});
		expect(input.zone_bend_range(Zone::Lower, BendRangeKind::Main)).to_equal(uint8_t{12});
	});

	it("replaces both zones as given through set_zones, resetting no range", _ {
		auto input = with_lower(7);
		(void)input.apply(bend(0, 12));
		const auto effects = input.set_zones(MpeZones::with_last_members(3, 12));
		expect(input.zones().lower_last_member()).to_equal(uint8_t{3});
		expect(input.zones().upper_last_member()).to_equal(uint8_t{12});
		expect(effects.zones_changed).to_equal(true);
		expect(effects.moved).to_equal(uint16_t{0xF0F0});
		expect(effects.bend_ranges.size()).to_equal(size_t{0});
		expect(input.zone_bend_range(Zone::Lower, BendRangeKind::Main)).to_equal(uint8_t{12});
	});

	it("reports an accepted MPE configuration as configured even when it changes nothing", _ {
		auto input = with_lower(7);
		const auto same = input.apply(mcm(0, 7));
		expect(same.configured).to_equal(true);
		expect(same.zones_changed).to_equal(false);
		expect(same.moved).to_equal(uint16_t{0});
		expect(input.apply(mcm(3, 7)).configured).to_equal(false);
		expect(input.apply(bend(0, 4)).configured).to_equal(false);
	});

	it("does nothing for any other parameter", _ {
		auto input = with_lower(7);
		const auto effects = input.apply(Rpn::from_msb(0, 2, 5));
		expect(effects.bend_ranges.size()).to_equal(size_t{0});
		expect(effects.zones_changed).to_equal(false);
		expect(effects.moved).to_equal(uint16_t{0});
	});
});
// clang-format on

CPPSPEC_SPEC(expression_input);
