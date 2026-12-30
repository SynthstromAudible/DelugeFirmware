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
#include "model/drum/drum.h"
#include "model/output.h"
#include "model/topology/drum_plays.h"
#include "model/topology/track_plays.h"
#include "model/topology/track_table.h"
#include "modulation/arpeggiator.h"

import std.compat;

namespace deluge::model {

namespace {
/// Whether a change from @p was to @p now restarts the arp (Kate, 2026-12-29: whenever these fields change).
bool restarts(const ArpSettings& was, const ArpSettings& now) noexcept {
	return was.preset != now.preset || was.octaveMode != now.octaveMode || was.noteMode != now.noteMode
	       || was.chordTypeIndex != now.chordTypeIndex;
}
} // namespace

// In SRAM with the render's code (not in sdram_sources.txt): the take runs it at the top of a block
void apply_plays(const TrackTable& table) noexcept {
	for (const TrackEntry& track : table.tracks) {
		track.runtime->playFrom(track.plays);
		for (std::size_t i = 0; i < track.rows.size(); ++i) {
			track.rows[i]->playFrom(track.row_plays[i]);
		}
	}
}

} // namespace deluge::model

// In SRAM with the render's code: apply_plays runs it
void Drum::playFrom(const deluge::model::DrumPlays& plays) noexcept {
	ArpSettings& settings = arpSettings;
	if (!(settings == plays.arp)) {
		if (deluge::model::restarts(settings, plays.arp)) {
			arpSettings.flagForceArpRestart = true;
		}
		settings = plays.arp;
	}
	// Only a row whose record holds generated values reads them: for the rest, the two flags
	if (plays.generated != playedGenerated_) {
		if (plays.generated) {
			static_cast<ArpGeneratedState&>(arpSettings) = *plays.generated;
		}
		playedGenerated_ = plays.generated;
	}
	played_ = {.channel = plays.channel, .note = plays.note};
#ifdef DELUGE_HOST
	playsSeeded_ = true;
#endif
}
