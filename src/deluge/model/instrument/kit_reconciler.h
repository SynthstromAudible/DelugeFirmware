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

import std.compat;

class Drum;
class Kit;
class Song;

namespace deluge::project {
struct Kit;
}

namespace deluge::model {

/// @brief Drums whose kit rows are gone, kept whole (bound to their records, their params backed up, their automation
///        and mappings kept) until the history settles them, so a row re-added within one edit takes its drum back
///        without rebuilding it. Settled, a drum whose row an undo step names is retired and its records stay (the
///        step's undo rebuilds it from them); any other is let go of, records and all. One per song.
class DrumHibernation {
public:
	DrumHibernation() = default;
	DrumHibernation(const DrumHibernation&) = delete;
	DrumHibernation& operator=(const DrumHibernation&) = delete;
	~DrumHibernation() = default;

	/// @brief Keep @p drum for the row @p id (the hibernation owns it until it is taken or let go of).
	void keep(project::KitRowId id, Drum* drum);
	/// @brief The drum kept for @p id, handed back to the caller; nullptr when none is kept.
	[[nodiscard]] Drum* take(project::KitRowId id);
	/// @brief Whether a drum is kept for @p id.
	[[nodiscard]] bool holds(project::KitRowId id) const;
	/// @brief Let go of the drum kept for @p id: its record, backed-up params, automation owner and mappings go with
	///        it, and the drum is retired. Nothing when none is kept.
	void let_go(::Song& song, project::KitRowId id);
	/// @brief Let go of every drum kept for a row of @p kit: the kit goes, and nothing can re-add its rows.
	void let_go_kit(::Song& song, const ::Kit& kit);
	/// @brief Let go of every drum kept: the song goes.
	void let_go_all(::Song& song);
	/// @brief The drums of @p song's rows go when the drum store's last retain on them does (released()).
	void follow_retains(::Song& song);
	/// @brief The last retain on @p id went (no version names its row any more): the drum kept for it is let go of, or
	///        the records a retired one left are (no step can re-add the row any more).
	void released(::Song& song, project::KitRowId id);
	/// @brief The history settles: every drum kept is retired, its records staying while a version retains its row
	///        (the drum store's retains), else let go of with them. No step keeps a live drum, nor the samples it
	///        leases.
	void settle(::Song& song);
	/// @brief A drum was built from the records a retired drum of @p id left: they are its own again.
	void rebuilt(project::KitRowId id);
	/// @brief Lets go of every drum kept for a row no version retains (one whose removal no step recorded).
	void let_go_unheld(::Song& song);
	/// @brief The memory the records of a drum kept or retired for @p id hold, for the undo budget; 0 for neither.
	[[nodiscard]] std::size_t record_bytes(const ::Song& song, project::KitRowId id) const noexcept;

private:
	/// @brief Retire @p drum, leaving its records in @p song for an undo to rebuild it from.
	static void retire(Drum* drum);
	/// @brief The records a retired drum of @p id left go: its record, its backed-up params and lanes, its mappings.
	static void forget_records(::Song& song, project::KitRowId id);

	std::vector<std::pair<project::KitRowId, Drum*>> drums_;
	std::vector<project::KitRowId> retired_; ///< Rows whose drum was retired with its records kept for a step.
	/// @brief The drum store's released follower, bound to its song by follow_retains().
	struct Released {
		DrumHibernation* hibernation;
		::Song* song;
		void operator()(project::KitRowId id) const { hibernation->released(*song, id); }
	};
	Released released_{.hibernation = this, .song = nullptr};
};

/// @brief [interaction] The track of @p kit in @p song's records, its rows taken from the kit's own the first time the
///        records see the kit on it; nullopt for a kit not on @p song's list or with no id. Writes only to seed.
[[nodiscard]] std::optional<project::TrackId> seed_kit_rows(::Song& song, const ::Kit& kit);
/// @brief [interaction] The records' rows of @p kit (its track record's kit), taken from the kit's own rows the first
///        time the records see the kit on its track; nullptr for a kit not on @p song's list or with no id.
[[nodiscard]] project::Kit* kit_record(::Song& song, const ::Kit& kit);
/// @brief [interaction] The records' rows of @p kit, to read: kit_record's, seeded as it seeds them the first time,
///        with the track's version kept (nothing copied).
[[nodiscard]] const project::Kit* kit_rows_record(::Song& song, const ::Kit& kit);

/// @brief [interaction] @p kit leaves its track (it hibernates, is taken off the song's list, is replaced or is
///        deleted): it holds its rows itself from now, and its track's record holds none (a kit put on the track
///        brings its own).
void release_kit_rows(::Song& song, ::Kit& kit);

/// @brief [interaction] A kit of @p song had its rows reordered: the topology is refreshed, and the MIDI mapping index
///        (which offers a row's bindings at its place in its kit) is rebuilt.
void kit_rows_reordered(const ::Song& song);

/// @brief [interaction] Forget the rows the records hold for track @p track: a kit put on the track (an instrument
///        replaced) brings its own, which the records take from it as when they first see a kit.
void forget_kit_rows(::Song& song, project::TrackId track);

/// @brief [interaction] Makes @p kit's pool follow its records: first a drum of the pool whose row is gone is detached
///        into the hibernation; then a row with no drum in the pool takes the drum the hibernation keeps for it, else
///        one built from its record (build_drum; a failed build leaves the row with no drum until the next record
///        write); the pool then holds exactly the rows' drums; then a clip row whose link names a drum of the pool it
///        does not hold takes that drum (NoteRow::setDrum), and one playing a drum the pool no longer holds plays none.
void reconcile_kit(::Song& song, ::Kit& kit);

/// @brief [interaction] reconcile_kit for every kit of @p song; run at the end of the outermost record write.
void reconcile_kit_rows(::Song& song);

} // namespace deluge::model
