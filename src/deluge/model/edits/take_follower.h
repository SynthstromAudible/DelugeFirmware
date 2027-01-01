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
/// @brief [interaction] What a song's take records (project::TakeRecords) do as an undo or redo puts them back: what
///        each recording pass began undone and redone, and the launch a clip took from the clip it replaced given back
///        and given again.

#include "model/clip/clip_writes.h"
#include "project/topology/ids.h"

import std.compat;
import deluge.project.change_feed;

class Song;

namespace deluge::edits {

/// @brief [interaction] What the session and playback do for a take record put back. The playback layer installs its
///        own (set_take_actions); with none installed, a record put back does nothing to the session.
class TakeActions {
public:
	TakeActions() = default;
	virtual ~TakeActions() = default;
	TakeActions(const TakeActions&) = delete;
	TakeActions& operator=(const TakeActions&) = delete;
	TakeActions(TakeActions&&) = delete;
	TakeActions& operator=(TakeActions&&) = delete;

	/// @brief The take on @p clip is undone: it aborts, and the clip goes off unless that would surprise.
	virtual void undo_take(::Song& song, project::ClipId clip) = 0;
	/// @brief The take on @p clip is redone: the clip goes on again.
	virtual void redo_take(::Song& song, project::ClipId clip) = 0;
	/// @brief The overdub @p clip is undone: it stops, and its launch goes to its output's other clip if it was on.
	/// @param removed How it played as the step's records took it out of the lists; null when it is still listed.
	/// @return Whether it was on.
	virtual bool undo_overdub(::Song& song, project::ClipId clip, const model::ClipLaunch* removed) = 0;
	/// @brief The overdub @p clip is redone: it comes back disarmed, and on again if @p was_on.
	virtual void redo_overdub(::Song& song, project::ClipId clip, bool was_on) = 0;
	/// @brief The playback a take started is undone: it stops.
	virtual void undo_playback() = 0;
	/// @brief The playback a take started is redone: it starts again.
	virtual void redo_playback() = 0;
};

/// @brief Installs @p actions as what every song's take records put back do; null installs none.
void set_take_actions(TakeActions* actions) noexcept;
/// @return The installed take actions, or null.
[[nodiscard]] TakeActions* take_actions() noexcept;

/// @brief [interaction] The follower of one song's take records. A restore's pairs are followed once every other
///        record of its step is back (the store is the feed's last): an undo hands each launch back, then stops
///        playback a take started, then each overdub, then aborts each take, each kind in the change's pair order
///        reversed; a redo gives each launch again, then redoes each take, then each overdub, then playback, each kind
///        in the pair order. Each pair is one clip's, and no two clips' actions bear on each other, so the order
///        across clips of a kind is the store's key order, not the order the passes began. A committed write is let
///        pass: what a pass marks has already begun, and a hand-over's writer gives its launch itself. Neither copied
///        nor moved: the feed refers to it in place.
class TakeFollower {
public:
	TakeFollower() = default;
	~TakeFollower() = default;
	TakeFollower(const TakeFollower&) = delete;
	TakeFollower& operator=(const TakeFollower&) = delete;
	TakeFollower(TakeFollower&&) = delete;
	TakeFollower& operator=(TakeFollower&&) = delete;

	/// @brief Follows, for @p song, the take records @p feed delivers.
	void follow_on(::Song& song, project::ChangeFeed& feed);
	/// @brief Follows @p change's take record pairs.
	void operator()(const project::Change& change);
	/// @brief Forgets the overdubs noted as on: the history is wiped, so no redo turns one on again.
	void forget() noexcept { overdubs_on_.clear(); }
	/// @return How many undone overdubs are noted as on, for their redo to turn on again.
	[[nodiscard]] std::size_t overdubs_noted_on() const noexcept { return overdubs_on_.size(); }

private:
	void undo_overdub(TakeActions& actions, project::ClipId id);
	void redo_overdub(TakeActions& actions, project::ClipId id);

	::Song* song_ = nullptr;
	/// The undone overdubs that were on: play state for their redo, never a record.
	std::vector<project::ClipId> overdubs_on_;
};

} // namespace deluge::edits
