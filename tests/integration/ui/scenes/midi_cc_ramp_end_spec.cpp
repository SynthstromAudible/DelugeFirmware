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
/// @brief A MIDI clip's CC lane playing a ramp takes the ramp's end value when the playhead reaches its node, as
/// MIDIParamCollection stepped it (every node's value taken): interpolating by ticks alone lands short of the end, and
/// the end would never be sent.

#include "definitions_cxx.hpp"
#include "model/clip/instrument_clip.h"
#include "model/instrument/midi_instrument.h"
#include "model/song/song.h"
#include "modulation/midi/midi_param_collection.h"
#include "modulation/params/lane_publication.h"
#include "processing/players/binding.h"
#include "processing/players/clip_player.h"

#include "support/song_fixture.h"
#include "support/song_load.h"

#include "cppspec.hpp"

#include "support/spec_main.h"

#include <cstdint>
#include <optional>
#include <string>

using namespace deluge::ui::scenes;

namespace {

/// A MIDI clip whose CC 35 ramps from 0x0A3D70A3 at 0 to 0x5C28F5C2 at 375, then steps to 0x20000000 at 576.
/// The lane's text is the current value, then each node's value and position, a position's top bit marking it
/// interpolated.
constexpr const char* kMidiSong = R"(<?xml version="1.0" encoding="UTF-8"?>
<song firmwareVersion="c1.3.0" earliestCompatibleFirmware="4.1.0-alpha" timePerTimerTick="229" timerTickFraction="-1342177280" inputTickMagnitude="2">
	<instruments>
		<midiChannel channel="2" suffix="-1" />
	</instruments>
	<sessionClips>
		<instrumentClip midiChannel="2" isPlaying="1" length="1536" section="0">
			<midiParams>
				<param>
					<cc>35</cc>
					<value>0x0A3D70A30A3D70A3800000005C28F5C28000017720000000000240</value>
				</param>
			</midiParams>
			<noteRows>
			</noteRows>
		</instrumentClip>
	</sessionClips>
</song>)";

constexpr int32_t kCc = 35;
constexpr int32_t kRampEnd = 0x5C28F5C2;
constexpr int32_t kRampEndPos = 375;
constexpr int32_t kLoopLength = 1536;

} // namespace

describe midi_cc_ramp_end(
    "a MIDI clip's CC lane playing a ramp", $ {
	    it(
	        "takes the ramp's end value at its end node", _ {
		        Song* song = spec::load_song(kMidiSong);
		        if (song == nullptr) {
			        expect(std::string{"no song"}).to_equal(std::string{"a song"});
			        return;
		        }
		        Song* const previous = currentSong;
		        spec::make_current(song);
		        MIDIInstrument* midi = nullptr;
		        for (Output* output = song->live.media.first_output; output != nullptr; output = output->next) {
			        if (output->type == OutputType::MIDI_OUT) {
				        midi = static_cast<MIDIInstrument*>(output);
			        }
		        }
		        auto* clip = midi != nullptr ? static_cast<InstrumentClip*>(midi->getActiveClip()) : nullptr;
		        MIDIParamCollection* ccs = clip != nullptr ? clip->paramManager.getMIDIParamCollection() : nullptr;
		        if (ccs == nullptr) {
			        expect(std::string{"no MIDI clip with CCs"}).to_equal(std::string{"a MIDI clip with CCs"});
			        spec::make_current(previous);
			        return;
		        }

		        deluge::modulation::publishDirtyLanes(true);
		        deluge::players::ClipPlayer& player = midi->clip_player();
		        player.bind(clip);

		        // Each tick as the clip's playhead moves: the position's interpolation ticks by ticks
		        for (int32_t pos = 0; pos <= kRampEndPos; ++pos) {
			        deluge::players::Advance advance;
			        advance.ticks_since_last = pos == 0 ? 0 : 1;
			        advance.at = {.pos = pos, .length = kLoopLength, .may_interpolate = false};
			        (void)player.advance_set(*ccs, advance);
		        }
		        expect(player.played(*ccs, kCc)).to_equal(std::optional<int32_t>{kRampEnd});

		        player.unbind();
		        spec::make_current(previous);
	        });
    });

CPPSPEC_SPEC(midi_cc_ramp_end)
