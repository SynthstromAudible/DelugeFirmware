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
/// @brief A kit's gate drum row ramps its arp rate by ticks alone: the row steps by ticks (a drum that is not a sound
/// does not interpolate by samples), so the kit's tick of its rows' samples leaves the ramp where the ticks put it.

#include "arp/params.h"
#include "arp/values.h"
#include "definitions_cxx.hpp"
#include "model/clip/instrument_clip.h"
#include "model/drum/drum.h"
#include "model/instrument/kit.h"
#include "model/model_stack.h"
#include "model/note/note_row.h"
#include "model/song/song.h"
#include "modulation/arpeggiator.h"
#include "modulation/params/lane_publication.h"
#include "processing/players/clip_player.h"
#include "processing/players/player_block.h"

#include "support/song_fixture.h"
#include "support/song_load.h"

#include <cstdint>
#include <optional>
#include <string>

#include "cppspec.hpp"
#include "support/spec_main.h"

using namespace deluge::ui::scenes;

namespace {

/// A kit with a gate drum arpeggiating, its row's arp rate ramping from 0x20000000 at 0 to 0x60000000 at 576 (the
/// render case RS_KIT_MIDI_ROWS's gate row).
constexpr const char* kKitSong = R"(<?xml version="1.0" encoding="UTF-8"?>
<song firmwareVersion="c1.3.0" earliestCompatibleFirmware="4.1.0-alpha" timePerTimerTick="229" timerTickFraction="-1342177280" inputTickMagnitude="2">
	<instruments>
		<kit presetName="RSK" presetFolder="KITS" defaultVelocity="100" modFXType="none" lpfMode="24dB">
			<soundSources>
				<gateOutput name="RSG" id="1" channel="0">
					<arpeggiator mode="arp" syncLevel="8" numOctaves="1" syncType="0" arpMode="arp" noteMode="up" octaveMode="up" />
				</gateOutput>
			</soundSources>
		</kit>
	</instruments>
	<sessionClips>
		<instrumentClip instrumentPresetName="RSK" instrumentPresetFolder="KITS" isPlaying="1" length="1536" section="0">
			<kitParams volume="0x00000000" />
			<noteRows>
				<noteRow drumId="1" noteDataWithSplitProb="0x0000000000000600404014000000">
					<soundParams arpeggiatorRate="0x2000000020000000800000006000000080000240" />
				</noteRow>
			</noteRows>
		</instrumentClip>
	</sessionClips>
</song>)";

constexpr int32_t kRampStart = 0x20000000;

/// The arp rate @p kit's clip player plays for @p row.
int32_t rate_of(Kit& kit, const NoteRow& row) {
	const std::optional<deluge::arp::Values> values = kit.clip_player().row_arp_values(row);
	return values ? (*values)[deluge::arp::param::kRate] : 0;
}

} // namespace

describe kit_row_arp_ramp(
    "a kit's gate drum row ramping its arp rate", $ {
	    it(
	        "moves its ramp by ticks alone, not again by the kit's samples", _ {
		        Song* song = spec::load_song(kKitSong);
		        if (song == nullptr) {
			        expect(std::string{"no song"}).to_equal(std::string{"a song"});
			        return;
		        }
		        Song* const previous = currentSong;
		        spec::make_current(song);
		        Kit* kit = nullptr;
		        for (Output* output = song->live.media.first_output; output != nullptr; output = output->next) {
			        if (output->type == OutputType::KIT) {
				        kit = static_cast<Kit*>(output);
			        }
		        }
		        auto* clip = kit != nullptr ? static_cast<InstrumentClip*>(kit->getActiveClip()) : nullptr;
		        if (clip == nullptr || std::ssize(clip->noteRows) != 1) {
			        expect(std::string{"no kit clip with one row"}).to_equal(std::string{"a kit clip with one row"});
			        spec::make_current(previous);
			        return;
		        }
		        NoteRow& row = clip->noteRows[0];
		        expect(row.drum).not_().to_be_null();
		        if (row.drum != nullptr) {
			        expect(static_cast<int32_t>(row.drum->type)).to_equal(static_cast<int32_t>(DrumType::GATE));
		        }

		        deluge::modulation::publishDirtyLanes(true);
		        deluge::players::ClipPlayer& player = kit->clip_player();
		        player.reserve_rows(2);
		        player.bind(clip);

		        // The row steps as NoteRow::processCurrentPos steps a gate drum's row: by ticks, not interpolating
		        alignas(ModelStackWithNoteRow) char memory[MODEL_STACK_MAX_SIZE]{};
		        ModelStackWithNoteRow* stack = setupModelStackWithTimelineCounter(memory, song, clip)
		                                           ->addNoteRow(clip->getNoteRowId(&row, 0), &row);
		        const auto step = [&](int32_t ticks) {
			        (void)kit->playersFor(*clip, row)
			            .advance(deluge::players::advanceAt(*stack, ticks, false, false, /*mayInterpolate=*/false));
		        };
		        clip->lastProcessedPos = 0;
		        step(0);
		        for (int32_t pos = 24; pos <= 96; pos += 24) {
			        clip->lastProcessedPos = pos;
			        step(24);
		        }
		        const int32_t ticked = rate_of(*kit, row);
		        // 96 ticks into a 576-tick ramp of 0x40000000: about a sixth of the way
		        expect(ticked).to_be_greater_than(kRampStart);

		        // The kit ticks its clip player's samples each block: the row's ramp stays where its ticks put it
		        player.tick_samples(4096);
		        expect(rate_of(*kit, row)).to_equal(ticked);

		        player.unbind();
		        spec::make_current(previous);
	        });
    });

CPPSPEC_SPEC(kit_row_arp_ramp)
