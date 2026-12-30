/// @file
/// @brief What the render plays from a track and a kit row: the arp's settings apart from what it generated.

#include "definitions_cxx.hpp"
#include "modulation/arpeggiator.h"

#include "cppspec.hpp"
#include "support/spec_main.h"

import std.compat;

// clang-format off
describe track_plays_spec_body("what the render plays from a track or a kit row", $ {
	it("sets an arp's settings without touching what it generated", _ {
		ArpeggiatorSettings arp;
		arp.notePattern[0] = 5;
		arp.lockedNoteProbabilityValues[0] = 9;
		ArpSettings settings;
		settings.mode = ArpMode::ARP;
		settings.numOctaves = 3;
		static_cast<ArpSettings&>(arp) = settings;
		expect(std::tuple{arp.mode, arp.numOctaves, arp.notePattern[0], arp.lockedNoteProbabilityValues[0]})
		    .to_equal(std::tuple{ArpMode::ARP, uint8_t{3}, int8_t{5}, int8_t{9}});
	});
});
// clang-format on

DELUGE_SPEC(track_plays_spec, track_plays_spec_body)
