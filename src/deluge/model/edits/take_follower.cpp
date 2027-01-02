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

#include "model/edits/take_follower.h"

#include "model/clip/clip_writes.h"
#include "model/clip/unlisted_clips.h"
#include "model/song/song.h"
#include "project/capture_stores.h"
#include "project/topology/ids.h"

import std.compat;
import deluge.project.change_feed;
import deluge.project.takes;

namespace deluge::edits {

namespace {

TakeActions* g_actions = nullptr; // NOLINT(cppcoreguidelines-avoid-non-const-global-variables): installed once at boot

} // namespace

void set_take_actions(TakeActions* actions) noexcept {
	g_actions = actions;
}

TakeActions* take_actions() noexcept {
	return g_actions;
}

void TakeFollower::follow_on(::Song& song, project::ChangeFeed& feed) {
	song_ = &song;
	feed.follow<project::TakeRecords>(*this);
}

void TakeFollower::operator()(const project::Change& change) {
	if (change.cause() != project::Cause::Restore) {
		return; // a committed write: what its pass marks has begun, and a hand-over's writer gave the launch
	}
	using project::TakeKind;
	const auto& pairs = change.pairs().template of<project::TakeRecords>();
	// A pair takes back what its replaced mark began when the mark goes, or an older one comes back
	const auto back = [](const auto& pair) { return project::takes_back(pair.before.get(), pair.after.get()); };
	// Undone: each launch back, then playback, the overdubs, the takes, in the pairs' order reversed
	for (const TakeKind kind : {TakeKind::LaunchHandOver, TakeKind::Playback, TakeKind::Overdub, TakeKind::Take}) {
		for (const auto& pair : pairs | std::views::reverse) {
			if (pair.key.kind != kind || !back(pair)) {
				continue;
			}
			if (kind == TakeKind::LaunchHandOver) {
				(void)model::clip_writes::give_launch(*song_, pair.before->from, pair.before->back);
			}
			else if (g_actions == nullptr) {
				continue; // nothing plays: no session to follow
			}
			else if (kind == TakeKind::Playback) {
				g_actions->undo_playback();
			}
			else if (kind == TakeKind::Overdub) {
				undo_overdub(*g_actions, pair.key.clip);
			}
			else {
				g_actions->undo_take(*song_, pair.key.clip);
			}
		}
	}
	// Redone: each launch again, then the takes, the overdubs, playback, in the pairs' order
	for (const TakeKind kind : {TakeKind::LaunchHandOver, TakeKind::Take, TakeKind::Overdub, TakeKind::Playback}) {
		for (const auto& pair : pairs) {
			if (pair.key.kind != kind || !pair.after || back(pair)) {
				continue;
			}
			if (kind == TakeKind::LaunchHandOver) {
				(void)model::clip_writes::give_launch(*song_, pair.key.clip, pair.after->launch);
			}
			else if (g_actions == nullptr) {
				continue;
			}
			else if (kind == TakeKind::Take) {
				g_actions->redo_take(*song_, pair.key.clip);
			}
			else if (kind == TakeKind::Overdub) {
				redo_overdub(*g_actions, pair.key.clip);
			}
			else {
				g_actions->redo_playback();
			}
		}
	}
}

void TakeFollower::undo_overdub(TakeActions& actions, project::ClipId id) {
	// Still listed when the step left it so; else the step's records took it out, and its keeper knows how it played
	std::optional<model::ClipLaunch> removed;
	if (song_->clipForId(std::to_underlying(id)) == nullptr) {
		removed = song_->live.unlisted_clips.launch_at_removal(id);
		if (!removed) {
			return; // the song holds it no more
		}
	}
	const bool was_on = actions.undo_overdub(*song_, id, removed ? &*removed : nullptr);
	std::erase(overdubs_on_, id);
	if (was_on) {
		overdubs_on_.push_back(id);
	}
}

void TakeFollower::redo_overdub(TakeActions& actions, project::ClipId id) {
	const bool was_on = std::ranges::contains(overdubs_on_, id);
	std::erase(overdubs_on_, id);
	actions.redo_overdub(*song_, id, was_on);
}

} // namespace deluge::edits
