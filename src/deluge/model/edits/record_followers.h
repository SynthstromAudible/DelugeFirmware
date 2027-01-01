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
/// @brief [interaction] What of the engine follows a song's records as an undo or redo restores them: one follower per
/// store, on the song's change feed (project::ChangeFeed).

#include "project/capture_stores.h"

import std.compat;
import deluge.project.change_feed;

class Song;

namespace deluge::edits {

/// @brief [interaction] The followers of one song's record changes. Each acts on a restore (an undo or a redo) as the
///        engine has always followed one; a committed write's follow-ups are still its writer's own, so a write
///        change is let pass. Neither copied nor moved: the feed refers to each follower in place.
class RecordFollowers {
public:
	RecordFollowers() = default;
	~RecordFollowers() = default;
	RecordFollowers(const RecordFollowers&) = delete;
	RecordFollowers& operator=(const RecordFollowers&) = delete;
	RecordFollowers(RecordFollowers&&) = delete;
	RecordFollowers& operator=(RecordFollowers&&) = delete;

	/// @brief Has @p song's engine follow the records @p feed delivers: one follower per store that has one (a track
	///        and the track order are followed at the end of their restore's RecordOperation, so they have none).
	void follow_on(::Song& song, project::ChangeFeed& feed);

private:
	/// @brief Store @p S's follower: the engine of @p song re-reads what a restore put back.
	template <class S>
	struct Follower {
		using Store = S;
		::Song* song; ///< set by follow_on(); the tuple value-initialises it to null
		void operator()(const project::Change& change) const;
	};

	std::tuple<Follower<project::OutputRecords>, Follower<project::BaselineRecords>, Follower<project::DrumRecords>,
	           Follower<project::ScaleRecord>, Follower<project::ClipModeRecords>, Follower<project::AudioClipRecords>,
	           Follower<project::ClipFieldRecords>, Follower<project::NoteRowRecords>,
	           Follower<project::ClipParamRecords>, Follower<project::BackedParamRecords>,
	           Follower<project::ParamLaneRecords>, Follower<project::MasterChainRecord>,
	           Follower<project::SongSettingsRecord>, Follower<project::MappingRecords>>
	    followers_;
};

} // namespace deluge::edits
