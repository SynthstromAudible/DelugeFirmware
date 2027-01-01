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

#include "model/clip/clip_writes.h"
#include "project/topology/ids.h"

import std.compat;

class Clip;
class Song;

namespace deluge::model {

/// @brief A clip handed back by UnlistedClips::take.
struct UnlistedClip {
	::Clip* clip{nullptr}; ///< The clip; null when none was kept.
	bool detached{false};  ///< Detached from its output by its removal (an undo re-attaches it); a made clip is not.
};

/// @brief Clips the song's lists do not hold, kept whole under their ids so an AddClip of the id lists the same object:
///        clips an Edit removed (their notes, params and automation kept, detached from their output with their links
///        kept), waiting for an undo; and clips made with their own recipe (a unique clone, a new clip, a take's),
///        still on their output, waiting to be handed in. One per song; a clip is let go of when nothing can add it
///        any more (the last step whose places name it goes: follow_retains(); or its removal went into no step:
///        let_go_unheld()), or with the song.
class UnlistedClips {
public:
	UnlistedClips() = default;
	UnlistedClips(const UnlistedClips&) = delete;
	UnlistedClips& operator=(const UnlistedClips&) = delete;
	~UnlistedClips() = default;

	/// @brief Keep @p clip, which an Edit or a restore removed, for the id @p id (it is owned here until it is taken or
	///        let go of). Its keeper has already stopped it, taken it out of its list and detached it from its output.
	/// @param launch_at_removal How it played in the session as it was removed, for code that hands its launch on.
	void keep(project::ClipId id, ::Clip* clip, std::optional<ClipLaunch> launch_at_removal = std::nullopt);
	/// @brief Keep @p clip, made with its own recipe and in no list, for its id @p id, until an AddClip lists it. It
	///        stays on its output.
	void keep_made(project::ClipId id, ::Clip* clip);
	/// @brief The clip kept for @p id, handed back to the caller; a null clip when none is kept.
	[[nodiscard]] UnlistedClip take(project::ClipId id);
	/// @brief Whether a clip is kept for @p id.
	[[nodiscard]] bool holds(project::ClipId id) const;
	/// @return The clip kept for @p id and whether its removal detached it, left kept; null when none is.
	[[nodiscard]] const UnlistedClip* find(project::ClipId id) const;
	/// @return How the clip kept for @p id played in the session as it was removed; nullopt for a made clip, or when
	///         none is kept.
	[[nodiscard]] std::optional<ClipLaunch> launch_at_removal(project::ClipId id) const;
	/// @brief Let go of the clip kept for @p id: its backed-up params and its mappings go, and it is retired (its
	///        record goes when it is freed). Nothing when none is kept. Runs outside any record write: the retire may
	///        wait on the render.
	void let_go(::Song& song, project::ClipId id);
	/// @brief Let go of every removed clip no step's places name (none retains it): its removal went into no step, so
	///        nothing can add it back. A made clip waiting to be handed in stays.
	void let_go_unheld(::Song& song);
	/// @brief Let go of every clip kept: the song goes, and nothing can reach them, so they are freed at once.
	void let_go_all(::Song& song);
	/// @brief The memory the clip kept for @p id holds, for the undo budget; 0 when none is kept.
	[[nodiscard]] std::size_t memory_bytes(project::ClipId id) const noexcept;
	/// @brief A clip of @p song's out of the lists stays kept while a version retains it (the clip store's retains);
	///        the last retain going lets go of it.
	void follow_retains(::Song& song);

private:
	struct Entry {
		project::ClipId id;
		UnlistedClip kept;
		std::optional<ClipLaunch> launch_at_removal;
	};
	std::vector<Entry> clips_;
	/// @brief The clip store's released follower, bound to its song by follow_retains().
	struct Released {
		UnlistedClips* clips;
		::Song* song;
		void operator()(project::ClipId id) const { clips->let_go(*song, id); }
	};
	Released released_{.clips = this, .song = nullptr};
};

} // namespace deluge::model
