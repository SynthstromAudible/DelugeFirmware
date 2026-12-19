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
#include "project/capture_stores.h"
#include "project/doc_drum.h"
#include "project/shared.h"
#include "project/version_capture.h"

namespace deluge::edits {

/// @brief A store's pairs put back one by one, with nothing of the runtime to follow them.
template <class S>
struct FollowDefault {
	/// @brief Each record of @p pairs holds its pair's after version.
	static void restore(Context& ctx, const project::PairsOf<S>& pairs) {
		for (const auto& pair : pairs) {
			S::restore(ctx.model, pair.key, pair.after);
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
};

/// @brief How store @p S's restores are put back and followed.
template <class S>
struct Follow : FollowDefault<S> {};

/// Each output re-reads its record (Output::projectRecord).
template <>
struct Follow<project::OutputRecords> : FollowDefault<project::OutputRecords> {
	static void restored(Context& ctx, const project::PairsOf<project::OutputRecords>& restored);
};

/// Each owner's params follow its baselines; the reverb's sidechain reads its params again.
template <>
struct Follow<project::BaselineRecords> : FollowDefault<project::BaselineRecords> {
	static void restored(Context& ctx, const project::PairsOf<project::BaselineRecords>& restored);
};

/// The tracks are put back inside one RecordOperation, at whose end the kits follow their rows and the track table
/// republishes: a track's restore is followed as it is made.
template <>
struct Follow<project::TrackRecords> : FollowDefault<project::TrackRecords> {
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

/// The master channel plays the chain as it stands now (model::followRecord).
template <>
struct Follow<project::MasterChainRecord> : FollowDefault<project::MasterChainRecord> {
	static void restored(Context& ctx, const project::PairsOf<project::MasterChainRecord>& restored);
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
