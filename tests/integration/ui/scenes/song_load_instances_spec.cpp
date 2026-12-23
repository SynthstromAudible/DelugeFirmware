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
/// @brief A track's arranger instances as a song file holds them: three hexadecimal fields a record (position, length,
/// clip). A record that is not hexadecimal ends the read, and the instances before it stay.

#include "model/song/song.h"

#include "support/arranger_behaviour.h"
#include "support/song_fixture.h"
#include "support/song_load.h"

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "cppspec.hpp"

using namespace deluge::ui::scenes;
namespace ab = deluge::ui::test::arranger_behaviour;

namespace {

/// A MIDI track with one session clip, and the instances @p instances names on the track.
std::string song_with_instances(std::string_view instances) {
	return std::string{R"(<?xml version="1.0" encoding="UTF-8"?>
<song firmwareVersion="c1.3.0" earliestCompatibleFirmware="4.1.0-alpha" timePerTimerTick="229" timerTickFraction="-1342177280" inputTickMagnitude="2">
	<instruments>
		<midiChannel channel="2" suffix="-1" clipInstances=")"}
	       + std::string{instances} + R"(" />
	</instruments>
	<sessionClips>
		<instrumentClip midiChannel="2" length="1536" section="0">
			<noteRows>
			</noteRows>
		</instrumentClip>
	</sessionClips>
</song>)";
}

/// Each instance's position on the song's first track, loaded from @p xml; empty if the song did not load.
std::vector<int32_t> instance_positions(const std::string& xml) {
	Song* song = spec::load_song(xml);
	if (song == nullptr) {
		return {};
	}
	Song* const previous = currentSong;
	spec::make_current(song);
	std::vector<int32_t> positions;
	for (const ab::Inst& instance : ab::insts(0)) {
		positions.push_back(instance.pos);
	}
	spec::make_current(previous);
	return positions;
}

} // namespace

// clang-format off
describe song_load_instances("a track's arranger instances, read from a song file", $ {
	it("reads every record", _ {
		const std::string xml =
		    song_with_instances("0x00000000000006000000000000000600000006000000000000000C000000060000000000");
		expect(instance_positions(xml)).to_equal(std::vector<int32_t>{0, 0x600, 0xC00});
	});

	it("stops at a record that is not hexadecimal, keeping the instances before it", _ {
		const std::string xml =
		    song_with_instances("0x000000000000060000000000000006000000060G0000000000000C000000060000000000");
		expect(instance_positions(xml)).to_equal(std::vector<int32_t>{0});
	});
});
// clang-format on

CPPSPEC_SPEC(song_load_instances)
