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

class Clip;
class Song;
enum class ArmState; // definitions_cxx.hpp

namespace deluge::model {

/// @brief Which of the song's clip lists.
enum class ClipList : uint8_t {
	SESSION,          ///< The session list: clips the grid shows and launches.
	ARRANGEMENT_ONLY, ///< Clips only arrangement instances play.
};

/// @brief What a clip plays as in the session and the views: handed from a clip to the one taking its place.
struct ClipLaunch {
	bool active_if_no_solo{false};
	bool soloing{false};
	ArmState arm{}; ///< Armed to launch, stop or solo at the bar (ArmState::OFF, its first, by default).
	int32_t last_processed_pos{0};
	uint8_t launch_macros{0}; ///< The session macro slots that launch it, a bit each.
	bool current{false};      ///< The clip the clip views show.
	bool sync_scaling{false}; ///< The clip the song's tempo scales to.
	bool operator==(const ClipLaunch&) const = default;
};

} // namespace deluge::model

/// @brief Writes to the song's clip records: its session and arrangement-only lists and each clip's track. Two kinds:
///        an Edit's writes, which the clips stage then makes the runtime follow; and the record-only writes of code
///        that still changes the runtime lists itself (a load, a pending overdub), which record
///        the change it made. Each runs inside a RecordOperation, so the outermost one reconciles.
namespace deluge::model::clip_writes {

/// @brief [interaction] Records where the runtime holds @p clip now: its place in the session or arrangement-only list
///        and its track, or, in neither list, that the model no longer holds it. The caller changed the runtime list
///        first; the runtime keeps the clip as it is.
/// @param song The clip's song.
/// @param clip A clip the caller put in, moved within or took out of a runtime list.
void adopt(::Song& song, ::Clip& clip);

/// @brief [interaction] Records that the model no longer holds @p clip, whose object the caller took out of its list
///        (and may have deleted).
/// @param song The clip's song.
/// @param clip The clip's id.
void forget(::Song& song, project::ClipId clip);

/// @brief [interaction] Records the runtime lists whole, each clip's track with them: a song read from a file or made
///        new, whose lists its reader built.
/// @param song The song.
void adopt_all(::Song& song);

/// @brief [interaction] An Edit's write: @p clip, on @p track, joins the session list at @p index (clamped to the
///        list). The clips stage makes the runtime follow.
/// @param song The song.
/// @param clip The clip's id.
/// @param track Its track.
/// @param index Its place in the session list.
void insert_session(::Song& song, project::ClipId clip, project::TrackId track, int32_t index);

/// @brief [interaction] An Edit's write: @p clip, on @p track, joins the arrangement-only list at @p index (clamped to
///        the list). The clips stage makes the runtime follow.
/// @param song The song.
/// @param clip The clip's id.
/// @param track Its track.
/// @param index Its place in the arrangement-only list.
void insert_arrangement(::Song& song, project::ClipId clip, project::TrackId track, int32_t index);

/// @brief [interaction] An Edit's write: @p clip leaves whichever list holds it, and the model.
/// @param song The song.
/// @param clip The clip's id.
void remove(::Song& song, project::ClipId clip);

/// @brief [interaction] An Edit's write: @p clip moves to @p index (clamped) in the session list.
/// @param song The song.
/// @param clip A session clip's id.
/// @param index Its new place.
void move_session(::Song& song, project::ClipId clip, int32_t index);

/// @brief [interaction] An Edit's move of @p clip to @p track: the clip's records name the track, and the clips stage
///        moves the runtime clip.
/// @param song  The song.
/// @param clip  A clip of either list.
/// @param track Its new track.
/// @param keep_rows_with_midi_input For an instrument clip: its rows with a learned MIDI input stay its rows.
void set_track(::Song& song, project::ClipId clip, project::TrackId track, bool keep_rows_with_midi_input = true);

/// @brief [interaction] An Edit's write: session clip @p clip moves to @p index (clamped) in the arrangement-only list
///        (a deleted session clip that arrangement instances still play).
/// @param song The song.
/// @param clip A session clip's id.
/// @param index Its place in the arrangement-only list.
void to_arrangement_only(::Song& song, project::ClipId clip, int32_t index = 0);

/// @brief [interaction] An Edit's write: arrangement-only clip @p clip moves to @p index (clamped) in the session list.
/// @param song The song.
/// @param clip An arrangement-only clip's id.
/// @param index Its place in the session list.
void to_session(::Song& song, project::ClipId clip, int32_t index);

/// @return Listed clip @p clip's launch state in @p song, or nullopt when it is not listed.
[[nodiscard]] std::optional<ClipLaunch> launch_of(::Song& song, project::ClipId clip);

/// @brief [interaction] An Edit's write: listed clip @p clip takes @p launch (a replaced clip's): plays, solos and arms
///        as it did, from its place, launched by its macros, shown and scaled to where it was.
/// @return False, with nothing changed, when @p clip is not listed.
bool give_launch(::Song& song, project::ClipId clip, const ClipLaunch& launch);

} // namespace deluge::model::clip_writes
