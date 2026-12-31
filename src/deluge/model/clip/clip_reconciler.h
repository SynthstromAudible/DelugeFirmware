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

#pragma once

#include "model/clip/clip_writes.h"
#include "project/topology/ids.h"

import std;

class Song;

namespace deluge::model {

/// @brief A clip to move to the track its place names, and how it goes.
struct ClipMove {
	project::ClipId clip;
	/// An instrument clip's rows with a learned MIDI input stay rows of its clip (InstrumentClip::changeInstrument).
	bool keep_rows_with_midi_input{true};
	/// A copy this stage just made, which may move to or from a kit: its original keeps its rows.
	bool copy{false};
	/// A restore put its place back on another track: the clip keeps the arp its fields' record holds, which the
	/// restore put back too, rather than take the synth's it moves to.
	bool keeps_arp{false};
	bool operator==(const ClipMove&) const = default;
};

/// @brief What the clips stage has still to do beyond what the clip places say: the clips Edits added as clones, with
///        their sources, and the clips Edits moved to another track, with how each goes. Which clips the lists gained,
///        lost or reordered the places tell (ClipPlaces::take_written).
struct ClipStagePending {
	/// Each clip an Edit added as a clone, with its source.
	std::vector<std::pair<project::ClipId, project::ClipId>> clone_sources;
	/// The clips Edits moved to another track: the stage moves each runtime clip its records' track no longer matches.
	std::vector<ClipMove> moved;
	/// Clips placed, in a revert, whose kept clip cannot go back yet: its output is not listed or adopted yet, or holds
	/// no params for it to take (bridge::can_take_parked). One revert's pairs put a clip back before the next puts its
	/// track or lanes back (a kit swap's copy, redone); the stage lists them once they are. None outlives the revert
	/// (ActionLogger::revert settles them).
	std::vector<project::ClipId> waiting;
};

/// @brief [interaction] The clips stage is to make @p clip, which the model holds and the runtime lacks, as a clone of
///        @p source (a clip the runtime holds): notes are not in the records, so this is the one place a clip is
///        copied from the runtime.
/// @param song The song.
/// @param clip The new clip's id.
/// @param source The clip to clone.
void clone_source(::Song& song, project::ClipId clip, project::ClipId source);

/// @brief [interaction] The clips stage: after a write or a restore changed the clip places, makes the runtime lists
///        match them. A clip placed that the runtime lacks is taken from the unlisted clips (a removed one back on its
///        output, stopped; a made one as its maker left it), or cloned from its noted source; a clip whose place went
///        is stopped, detached from its output with its links kept among the unlisted clips; both lists take the
///        places' order. A clip whose place names another track than its output's (an Edit's move, or a restore's) is
///        moved onto that track's output.
/// @param song The song.
void reconcile_clips(::Song& song);

/// @brief [interaction] Ends a revert's waits: each clip still waiting (ClipStagePending::waiting) is taken back, or
///        left unmade as a clip there is nothing to make from, by a reconcile outside the revert. Called once a revert
///        is whole.
/// @param song The song.
void settle_waiting_clips(::Song& song);

} // namespace deluge::model
