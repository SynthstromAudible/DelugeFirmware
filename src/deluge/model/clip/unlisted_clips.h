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

#include <cstddef>
#include <utility>
#include <vector>

class Clip;
class Song;

namespace deluge::model {

/// @brief Clips the song's lists do not hold, kept whole under their ids: clips an Edit removed (their notes, params
///        and automation kept, detached from their output with their links kept), waiting for an undo to re-add them.
///        One per song; a clip is let go of when nothing can re-add it any more, or with the song.
class UnlistedClips {
public:
	UnlistedClips() = default;
	UnlistedClips(const UnlistedClips&) = delete;
	UnlistedClips& operator=(const UnlistedClips&) = delete;
	~UnlistedClips() = default;

	/// @brief Keep @p clip for the id @p id (it is owned here until it is taken or let go of). Its keeper has
	///        already stopped it and taken it out of its list.
	void keep(project::ClipId id, ::Clip* clip);
	/// @brief The clip kept for @p id, handed back to the caller; nullptr when none is kept.
	[[nodiscard]] ::Clip* take(project::ClipId id);
	/// @brief Whether a clip is kept for @p id.
	[[nodiscard]] bool holds(project::ClipId id) const;
	/// @brief Let go of the clip kept for @p id: its backed-up params and its mappings go, and it is retired (its
	///        record goes when it is freed). Nothing when none is kept. Runs outside any record write: the retire may
	///        wait on the render.
	void let_go(::Song& song, project::ClipId id);
	/// @brief Let go of every clip kept: the song goes, and nothing can reach them, so they are freed at once.
	void let_go_all(::Song& song);
	/// @brief The memory the clip kept for @p id holds, for the undo budget; 0 when none is kept.
	[[nodiscard]] std::size_t memory_bytes(project::ClipId id) const noexcept;

private:
	std::vector<std::pair<project::ClipId, ::Clip*>> clips_;
};

} // namespace deluge::model
