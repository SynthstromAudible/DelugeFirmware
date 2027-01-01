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

import std.compat;

class Output;
class Song;

namespace deluge::model {

/// @brief What the track reconciler keeps of a song's output list between its runs.
struct TrackListState {
	/// The list as the reconciler (or a song's read, or a hold's detach) last left it: a list found otherwise at its
	/// next run was spliced behind the records' back.
	std::vector<Output*> built;
	/// How many TrackListHolds are open: while any is, the list is left as it stands.
	int32_t holds{0};
	/// Lists found spliced behind the records' back (a debug build freezes on the first).
	uint32_t desyncs{0};
	/// Runs made while no read or hold left the list as it stands: the follow-up a change costs.
	uint32_t runs{0};
	/// Outputs whose engine half a caller let go of before their tracks went (Song::releaseFromList, with its own
	/// choice of auditioning and while a kit's rows could still be read from its track): the reconciler lets go of
	/// them no second time. Emptied at each run's end.
	std::vector<Output*> released;
};

/// @brief [interaction] Makes @p song's output list follow its records: the list becomes the topology's tracks in
///        order, each its output with the track's id. An output the list lacks is taken from the song's pool (parked or
///        handed in); one the list holds whose track is gone leaves it, its engine half let go as removal does (no
///        auditioning, a kit's rows its own), and is handed in to the pool for its caller to take or the operation's
///        end to park. The only writer of the list outside a song's read and its teardown. Nothing while the song is
///        read, or while a TrackListHold is open.
/// @param song The song whose list follows its records.
void reconcile_tracks(::Song& song);

/// @brief [interaction] Notes @p song's list as it stands as the one its records name (a song's read seeded them
///        from it), so the reconciler's next run finds it unspliced.
void note_list_built(::Song& song);

/// @brief Holds @p song's list as it stands: the reconciler leaves it alone until the last hold ends, and runs then.
///        An output replacing another holds it from taking the old one off the list until the records name the new.
class TrackListHold {
public:
	explicit TrackListHold(::Song& song);
	~TrackListHold();
	TrackListHold(const TrackListHold&) = delete;
	TrackListHold& operator=(const TrackListHold&) = delete;
	TrackListHold(TrackListHold&&) = delete;
	TrackListHold& operator=(TrackListHold&&) = delete;

	/// @brief Takes @p output off the list, with the render held off; the records follow before the hold ends.
	/// @return The place @p output held, or -1 when it was not listed.
	int32_t take_out(Output& output);
	/// @brief Lists @p output at @p place (past the end: last), with the render held off; the records follow before
	///        the hold ends.
	void put_in(Output& output, int32_t place);

private:
	::Song& song_;
};

} // namespace deluge::model
