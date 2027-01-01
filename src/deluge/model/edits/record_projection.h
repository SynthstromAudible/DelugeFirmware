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
/// @file
/// @brief How an undo or redo puts back the records it restores, store by store (capture_stores.h): each store's Follow
/// says how its pairs go back and whether they may. What of the engine reads them again follows them through the song's
/// change feed (record_followers.h).

#include "model/edits/edit.h"
#include "model/edits/write_recorder.h"
#include "project/backed_params.h"
#include "project/baselines.h"
#include "project/capture_stores.h"
#include "project/captured_versions.h"
#include "project/doc_drum.h"
#include "project/doc_note_row.h"
#include "project/doc_output.h"
#include "project/note_address.h"
#include "project/param_address.h"
#include "project/param_automation.h"
#include "project/shared.h"
#include "project/song_settings.h"
#include "project/topology/ids.h"
#include "project/topology/topology.h"

import deluge.project.row_order;

namespace deluge::edits {

/// @brief A store's pairs put back one by one, any of them admitted.
template <class S>
struct FollowDefault {
	/// @brief Each record of @p pairs holds its pair's after version.
	static void restore(Context& ctx, const project::PairsOf<S>& pairs) {
		for (const auto& pair : pairs) {
			S::restore(ctx.model, pair.key, pair.after, sink<S>(ctx.model));
		}
	}
	/// @return Whether @p key may go back to @p back: false refuses the step.
	static bool admits(const Context& /*ctx*/, const S::Key& /*key*/,
	                   const project::Shared<typename S::Record>& /*back*/) {
		return true;
	}
	/// @return What @p key holds once it goes back to @p back from @p current.
	static project::Shared<typename S::Record> settled(const Context& /*ctx*/, const S::Key& /*key*/,
	                                                   project::Shared<typename S::Record> back,
	                                                   const project::Shared<typename S::Record>& /*current*/) {
		return back;
	}
	/// @return @p current as a pair whose step left @p key at @p left judges it: what changed since that the pair
	///         holds no claim on is taken as the step left it.
	static project::Shared<typename S::Record> judged(const Context& /*ctx*/, const S::Key& /*key*/,
	                                                  project::Shared<typename S::Record> current,
	                                                  const project::Shared<typename S::Record>& /*left*/) {
		return current;
	}
};

/// @brief A param manager's pair judges and puts back its structure alone (which lanes exist, its cables, its CCs):
///        each lane's content is the lane store's (project::ParamLaneRecords), which judges and puts it back.
template <class S>
struct FollowManager : FollowDefault<S> {
	/// @return @p back's structure with @p current's lanes.
	static project::Shared<project::DocParamManager> settled(const Context& /*ctx*/, const S::Key& /*key*/,
	                                                         project::Shared<project::DocParamManager> back,
	                                                         const project::Shared<project::DocParamManager>& current) {
		if (!back || !current) {
			return back;
		}
		return project::Shared<project::DocParamManager>::make(project::with_lanes_of(*back, *current));
	}
	/// @return @p current's structure with @p left's lanes.
	static project::Shared<project::DocParamManager> judged(const Context& /*ctx*/, const S::Key& /*key*/,
	                                                        project::Shared<project::DocParamManager> current,
	                                                        const project::Shared<project::DocParamManager>& left) {
		if (!current || !left) {
			return current;
		}
		return project::Shared<project::DocParamManager>::make(project::with_lanes_of(*current, *left));
	}
};

/// @brief How store @p S's restores are put back, and whether they may be.
template <class S>
struct Follow : FollowDefault<S> {};

/// An output's record lives as long as the output (listed, or in the song's pool): an undo erases none whose output is
/// still there, and refuses to bring one back whose output is gone.
template <>
struct Follow<project::OutputRecords> : FollowDefault<project::OutputRecords> {
	static bool admits(const Context& ctx, const uint32_t& key, const project::Shared<project::DocOutput>& back);
	static project::Shared<project::DocOutput> settled(const Context& ctx, const uint32_t& key,
	                                                   project::Shared<project::DocOutput> back,
	                                                   const project::Shared<project::DocOutput>& current);
};

/// An output's baselines live as long as the output, as its record does.
template <>
struct Follow<project::BaselineRecords> : FollowDefault<project::BaselineRecords> {
	static bool admits(const Context& ctx, const project::OwnerId& key,
	                   const project::Shared<project::DocBaselines>& back);
	/// @return Whether the routes the step leaves @p key (Context::step_end) keep each of its sets within a voice's
	///         routes, or no fuller than it is now: false refuses the step with Error::TooManyPatchCables.
	static bool fits(const Context& ctx, const project::OwnerId& key,
	                 const project::Shared<project::DocBaselines>& back,
	                 const project::PairsOf<project::BaselineRecords>& pairs);
	static project::Shared<project::DocBaselines> settled(const Context& ctx, const project::OwnerId& key,
	                                                      project::Shared<project::DocBaselines> back,
	                                                      const project::Shared<project::DocBaselines>& current);
};

/// The tracks and their order are put back inside one RecordOperation (restore_and_follow), at whose end the list
/// follows them, the kits follow their rows and the track table republishes. An undo refuses to bring back a track
/// whose output the song no longer holds (listed or in its pool).
template <>
struct Follow<project::TrackRecords> : FollowDefault<project::TrackRecords> {
	static bool admits(const Context& ctx, const project::TrackId& key, const project::Shared<project::Track>& back);
	static void restore(Context& ctx, const project::PairsOf<project::TrackRecords>& pairs);
};

/// A clip's place is put back as a record, and the clips stage makes the runtime lists follow at the restore's
/// operation end: an undo refuses to bring back a place whose clip the song no longer holds (listed, or kept unlisted).
template <>
struct Follow<project::ClipPlaceRecords> : FollowDefault<project::ClipPlaceRecords> {
	static bool admits(const Context& ctx, const project::ClipId& key, const project::Shared<project::ClipPlace>& back);
};

/// A drum's record lives as long as its drum (in a kit, or kept by the hibernation): an undo erases none whose drum
/// is still there, and refuses to bring one back whose drum is gone.
template <>
struct Follow<project::DrumRecords> : FollowDefault<project::DrumRecords> {
	static bool admits(const Context& ctx, const uint32_t& key, const project::Shared<project::DocDrum>& back);
	static project::Shared<project::DocDrum> settled(const Context& ctx, const uint32_t& key,
	                                                 project::Shared<project::DocDrum> back,
	                                                 const project::Shared<project::DocDrum>& current);
};

/// A note row goes back as a version of it: one brought back is made under its id, which a clip that does not hold its
/// rows' presence (a kit clip, whose rows come with their drums) refuses, as it refuses one whose pitch another row of
/// the clip now holds.
template <>
struct Follow<project::NoteRowRecords> : FollowDefault<project::NoteRowRecords> {
	/// @return Whether @p key may go back to @p back, the step's row pairs being @p pairs: a row there takes it; a
	///         melodic row comes back where no row keeps its pitch once the step's other rows go back (a kit row comes
	///         back with its drum, never by its own record).
	static bool admits_among(const Context& ctx, const project::NoteRowAddress& key,
	                         const project::Shared<project::DocNoteRow>& back,
	                         const project::PairsOf<project::NoteRowRecords>& pairs);
	/// @brief The rows go back dropped first, then the rows there (each clip's rows sorted by pitch again), then the
	///        rows made: a row made back finds its pitch freed and its place in order.
	static void restore(Context& ctx, const project::PairsOf<project::NoteRowRecords>& pairs);
};

/// A kit clip's order is judged and put back by the rows its step names alone: a row made since by no step (an empty
/// row a drum's creator makes) refuses nothing, and keeps its place before the row it precedes.
template <>
struct Follow<project::RowOrderRecords> : FollowDefault<project::RowOrderRecords> {
	/// @return @p current's rows that @p left names, in @p current's order.
	static project::Shared<project::RowOrder> judged(const Context& /*ctx*/, const uint32_t& /*key*/,
	                                                 project::Shared<project::RowOrder> current,
	                                                 const project::Shared<project::RowOrder>& left) {
		if (!current || !left) {
			return current;
		}
		return project::Shared<project::RowOrder>::make(project::named_in(*current, *left));
	}
	/// @return @p back, with each row of @p current that neither it nor @p left names before the row it precedes
	///         there.
	static project::Shared<project::RowOrder> settled_after(const Context& /*ctx*/, const uint32_t& /*key*/,
	                                                        project::Shared<project::RowOrder> back,
	                                                        const project::Shared<project::RowOrder>& current,
	                                                        const project::Shared<project::RowOrder>& left) {
		if (!back || !current || !left) {
			return back;
		}
		return project::Shared<project::RowOrder>::make(project::merged_into(*back, *current, *left));
	}
};

/// A clip's own param manager goes back while its clip is there (listed, or kept unlisted for an undo); an undo refuses
/// to bring one back for a clip that is gone.
template <>
struct Follow<project::ClipParamRecords> : FollowManager<project::ClipParamRecords> {
	static bool admits(const Context& ctx, const uint32_t& key, const project::Shared<project::DocParamManager>& back);
};

/// An instrument's or drum's param managers go back while the owner is there (listed or parked, in a kit or
/// hibernated); an undo refuses to bring one back for an owner that is gone.
template <>
struct Follow<project::BackedParamRecords> : FollowManager<project::BackedParamRecords> {
	static bool admits(const Context& ctx, const project::BackedParamKey& key,
	                   const project::Shared<project::DocParamManager>& back);
	/// @return Whether @p back's cables keep the set within a voice's routes over the baselines the step leaves
	///         (Context::step_end, else the live ones), or no fuller than it is now: false refuses the step with
	///         Error::TooManyPatchCables. A set going back to the version its pair holds (no write since to take in)
	///         was that full once, and fits.
	static bool fits(const Context& ctx, const project::BackedParamKey& key,
	                 const project::Shared<project::DocParamManager>& back,
	                 const project::PairsOf<project::BackedParamRecords>& pairs);
};

/// Each lane goes back with its working copy's take ended first (no command the render makes reaches a copy of what
/// it replaced), and its played value noted: its follower (RecordFollowers) tells its collection.
template <>
struct Follow<project::ParamLaneRecords> : FollowDefault<project::ParamLaneRecords> {
	static void restore(Context& ctx, const project::PairsOf<project::ParamLaneRecords>& pairs);
	/// @return @p left where @p current and @p left are an absent lane and one that plays as absent (unautomated at
	///         offset 0), either way: a look-up may make a dropped lane again, empty, and a write may leave one so.
	///         Else @p current.
	static project::Shared<project::DocAutoParam> judged(const Context& /*ctx*/, const project::ParamAddress& /*key*/,
	                                                     project::Shared<project::DocAutoParam> current,
	                                                     const project::Shared<project::DocAutoParam>& left) {
		const auto absent = [](const project::Shared<project::DocAutoParam>& lane) {
			return !lane || project::ParamLaneRecords::plays_as_absent(*lane);
		};
		return !current != !left && absent(current) && absent(left) ? left : current;
	}
};

/// An undo refuses to bring back a sync-scaling clip the song no longer holds.
template <>
struct Follow<project::SongSettingsRecord> : FollowDefault<project::SongSettingsRecord> {
	static bool admits(const Context& ctx, const std::monostate& key,
	                   const project::Shared<project::SongSettings>& back);
};

/// @brief Puts back every record of @p restored (each its after version), store by store in the list's order, then
///        delivers them to the song's change feed as a restore, for the engine's followers (RecordFollowers).
void restore_and_follow(Context& ctx, const project::CapturedVersions& restored);

} // namespace deluge::edits
