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

#include "project/topology/ids.h"

import std;

class Song;

namespace deluge::model {

/// @brief A clip an Edit moved to another track, and how it goes.
struct ClipMove {
	project::ClipId clip;
	/// An instrument clip's rows with a learned MIDI input stay rows of its clip (InstrumentClip::changeInstrument).
	bool keep_rows_with_midi_input{true};
	/// A copy this stage just made, which may move to or from a kit: its original keeps its rows.
	bool copy{false};
	bool operator==(const ClipMove&) const = default;
};

/// @brief What the clips stage has still to do: whether an Edit wrote the clip lists since it last ran, the clips those
///        writes added as clones or removed, and the clips Edits moved to another track. Writes that record a change
///        the runtime already made (a load, a take) leave it alone, so the stage never acts on a list a gesture is part
///        way through changing.
struct ClipStagePending {
	/// Whether an Edit wrote the clip lists since the stage last ran.
	bool lists_written{false};
	/// Each clip an Edit added as a clone, with its source.
	std::vector<std::pair<project::ClipId, project::ClipId>> clone_sources;
	/// The clips Edits took out of the model: the only runtime clips the stage stops and keeps unlisted.
	std::vector<project::ClipId> removed;
	/// The clips Edits moved to another track: the stage moves each runtime clip its records' track no longer matches.
	std::vector<ClipMove> moved;
};

/// @brief [interaction] The clips stage is to make @p clip, which the model holds and the runtime lacks, as a clone of
///        @p source (a clip the runtime holds): notes are not in the records, so this is the one place a clip is
///        copied from the runtime.
/// @param song The song.
/// @param clip The new clip's id.
/// @param source The clip to clone.
void clone_source(::Song& song, project::ClipId clip, project::ClipId source);

/// @brief [interaction] The clips stage: after an Edit wrote the clip lists, makes the runtime lists match the
///        model's. A clip the model holds and the runtime lacks is taken from the unlisted clips (a removed one back on
///        its output, stopped; a made one as its maker left it), or cloned from its noted source; a clip an Edit
///        removed is stopped, detached from its output with its links kept among the unlisted clips; both lists take
///        the model's order. A clip an Edit moved to another track is moved onto that track's output.
/// @param song The song.
void reconcile_clips(::Song& song);

} // namespace deluge::model
