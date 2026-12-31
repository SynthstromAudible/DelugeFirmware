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
#ifdef DELUGE_HOST
/// The plays apply_plays() copied (plays_applied()).
std::atomic<uint32_t> g_plays_applied{0};
#endif

/// Whether a change from @p was to @p now restarts the arp (Kate, 2026-12-29: whenever these fields change).
bool restarts(const ArpSettings& was, const ArpSettings& now) noexcept {
	return was.preset != now.preset || was.octaveMode != now.octaveMode || was.noteMode != now.noteMode
	       || was.chordTypeIndex != now.chordTypeIndex;
}
} // namespace

// In SRAM with the render's code (not in sdram_sources.txt): the take runs it at the top of a block
namespace {
/// Whether an object that last took plays of @p played already plays an entry of @p stamp: equal stamps name equal
/// plays, and an entry no table stamped (0) is always taken.
[[nodiscard]] bool plays(uint32_t played, uint32_t stamp) noexcept {
	return stamp != 0 && played == stamp;
}
} // namespace

void apply_plays(const TrackTable& table) noexcept {
	for (const TrackEntry& track : table.tracks) {
		if (!plays(track.runtime->playedStamp(), track.plays_stamp)) {
			track.runtime->playFrom(track.plays, track.plays_stamp);
#ifdef DELUGE_HOST
			g_plays_applied.fetch_add(1, std::memory_order_relaxed);
#endif
		}
		for (std::size_t i = 0; i < track.rows.size(); ++i) {
			const uint32_t stamp = i < track.row_stamps.size() ? track.row_stamps[i] : 0;
			if (!plays(track.rows[i]->playedStamp(), stamp)) {
				track.rows[i]->playFrom(track.row_plays[i], stamp);
#ifdef DELUGE_HOST
				g_plays_applied.fetch_add(1, std::memory_order_relaxed);
#endif
			}
		}
	}
}

#ifdef DELUGE_HOST
uint32_t plays_applied() noexcept {
	return g_plays_applied.load(std::memory_order_relaxed);
}
#endif

} // namespace deluge::model

// In SRAM with the render's code: apply_plays runs it
void Drum::playFrom(const deluge::model::DrumPlays& plays, uint32_t stamp) noexcept {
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
	playedStamp_ = stamp;
#ifdef DELUGE_HOST
	playsSeeded_ = true;
#endif
}
