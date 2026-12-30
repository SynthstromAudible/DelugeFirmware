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
/// @brief How the runtime follows the records an undo or redo restored, store by store (capture_stores.h): each
/// store's Follow says how its pairs are put back and what of the runtime reads them again.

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

namespace deluge::edits {

/// @brief A store's pairs put back one by one, with nothing of the runtime to follow them.
template <class S>
struct FollowDefault {
	/// @brief Each record of @p pairs holds its pair's after version.
	static void restore(Context& ctx, const project::PairsOf<S>& pairs) {
		for (const auto& pair : pairs) {
			S::restore(ctx.model, pair.key, pair.after, sink<S>(ctx.model));
		}
	}
	/// @brief The runtime follows @p restored, each record's version before (before) and now (after).
	static void restored(Context& /*ctx*/, const project::PairsOf<S>& /*restored*/) {}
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

/// @brief How store @p S's restores are put back and followed.
template <class S>
struct Follow : FollowDefault<S> {};

/// Each output re-reads its record (Output::projectRecord). An output's record lives as long as the output (listed, or
/// in the song's pool): an undo erases none whose output is still there, and refuses to bring one back whose output is
/// gone.
template <>
struct Follow<project::OutputRecords> : FollowDefault<project::OutputRecords> {
	static bool admits(const Context& ctx, const uint32_t& key, const project::Shared<project::DocOutput>& back);
	static project::Shared<project::DocOutput> settled(const Context& ctx, const uint32_t& key,
	                                                   project::Shared<project::DocOutput> back,
	                                                   const project::Shared<project::DocOutput>& current);
	static void restored(Context& ctx, const project::PairsOf<project::OutputRecords>& restored);
};

/// Each owner's params follow its baselines; the reverb's sidechain reads its params again. An output's baselines live
/// as long as the output, as its record does.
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
	static void restored(Context& ctx, const project::PairsOf<project::BaselineRecords>& restored);
};

/// The tracks and their order are put back inside one RecordOperation (restore_and_follow), at whose end the list
/// follows them, the kits follow their rows and the track table republishes. An undo refuses to bring back a track
/// whose output the song no longer holds (listed or in its pool).
template <>
struct Follow<project::TrackRecords> : FollowDefault<project::TrackRecords> {
	static bool admits(const Context& ctx, const project::TrackId& key, const project::Shared<project::Track>& back);
	static void restore(Context& ctx, const project::PairsOf<project::TrackRecords>& pairs);
};

/// A drum's record lives as long as its drum (in a kit, or kept by the hibernation): an undo erases none whose drum
/// is still there, and refuses to bring one back whose drum is gone. Each drum in a kit re-reads its record
/// (Drum::projectRecord: its identity, arp, and a sound's slot); a hibernated one re-reads it when it wakes.
template <>
struct Follow<project::DrumRecords> : FollowDefault<project::DrumRecords> {
	static bool admits(const Context& ctx, const uint32_t& key, const project::Shared<project::DocDrum>& back);
	static project::Shared<project::DocDrum> settled(const Context& ctx, const uint32_t& key,
	                                                 project::Shared<project::DocDrum> back,
	                                                 const project::Shared<project::DocDrum>& current);
	static void restored(Context& ctx, const project::PairsOf<project::DrumRecords>& restored);
};

/// A clip's mode moves its rows across the pads: their colours are worked out again.
template <>
struct Follow<project::ClipModeRecords> : FollowDefault<project::ClipModeRecords> {
	static void restored(Context& ctx, const project::PairsOf<project::ClipModeRecords>& restored);
};

/// A clip's fields go back as a version of them: the clip's engine copies follow (bridge::project_clip_fields), a clip
/// whose length or direction went back plays from its next tick, and its colour is drawn again.
template <>
struct Follow<project::ClipFieldRecords> : FollowDefault<project::ClipFieldRecords> {
	static void restored(Context& ctx, const project::PairsOf<project::ClipFieldRecords>& restored);
};

/// An audio clip's record goes back with its sample: the clip follows it (AudioClip::followRecord).
template <>
struct Follow<project::AudioClipRecords> : FollowDefault<project::AudioClipRecords> {
	static void restored(Context& ctx, const project::PairsOf<project::AudioClipRecords>& restored);
};

/// A note row goes back as a version of it: one brought back is made under its id, which a clip that does not hold its
/// rows' presence (a kit clip, whose rows come with their drums) refuses, as it refuses one whose pitch another row of
/// the clip now holds. Each clip a row went back in plays it from its next tick.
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
	static void restored(Context& ctx, const project::PairsOf<project::NoteRowRecords>& restored);
};

/// A clip's own param manager goes back while its clip is there (listed, or kept unlisted for an undo); an undo refuses
/// to bring one back for a clip that is gone. The clip's sets follow the manager (follow_param_set): each lane
/// republished, each cable and CC that came or went patched again. A manager erased leaves them reading no lanes.
template <>
struct Follow<project::ClipParamRecords> : FollowManager<project::ClipParamRecords> {
	static bool admits(const Context& ctx, const uint32_t& key, const project::Shared<project::DocParamManager>& back);
	static void restored(Context& ctx, const project::PairsOf<project::ClipParamRecords>& restored);
};

/// An instrument's or drum's param managers go back while the owner is there (listed or parked, in a kit or
/// hibernated); an undo refuses to bring one back for an owner that is gone. Each set bound to a manager follows it, as
/// a clip's does.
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
	static void restored(Context& ctx, const project::PairsOf<project::BackedParamRecords>& restored);
};

/// Each lane goes back with its working copy's take ended first (no command the render makes reaches a copy of what
/// it replaced), and its collection is told: an unautomated lane plays its value now, an automated one from the
/// playhead.
template <>
struct Follow<project::ParamLaneRecords> : FollowDefault<project::ParamLaneRecords> {
	static void restore(Context& ctx, const project::PairsOf<project::ParamLaneRecords>& pairs);
	static void restored(Context& ctx, const project::PairsOf<project::ParamLaneRecords>& restored);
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

/// The master channel plays the chain as it stands now (model::followRecord).
template <>
struct Follow<project::MasterChainRecord> : FollowDefault<project::MasterChainRecord> {
	static void restored(Context& ctx, const project::PairsOf<project::MasterChainRecord>& restored);
};

/// The runtime follows the song's settings (bridge::project_song_settings): the clock, the sync-scaling clip, the
/// reverb. An undo back below 1000 BPM while playing resets the play position, unless the arrangement records. An undo
/// refuses to bring back a sync-scaling clip the song no longer holds.
template <>
struct Follow<project::SongSettingsRecord> : FollowDefault<project::SongSettingsRecord> {
	static bool admits(const Context& ctx, const std::monostate& key,
	                   const project::Shared<project::SongSettings>& back);
	static void restored(Context& ctx, const project::PairsOf<project::SongSettingsRecord>& restored);
};

/// The engine fields the table plays (commands, inputs) are projected again from it, and the learned knobs' index is
/// rebuilt before the next message.
template <>
struct Follow<project::MappingRecords> : FollowDefault<project::MappingRecords> {
	static void restored(Context& ctx, const project::PairsOf<project::MappingRecords>& restored);
};

/// @brief Puts back every record of @p restored (each its after version), store by store in the list's order, and has
///        the runtime follow them.
void restore_and_follow(Context& ctx, const project::CapturedVersions& restored);

/// @brief Has the runtime follow the records an undo or redo restored, store by store.
/// @param ctx      The edit's context.
/// @param restored Each record restored, with the version it held before (before) and holds now (after).
void project_restored(Context& ctx, const project::CapturedVersions& restored);

} // namespace deluge::edits
