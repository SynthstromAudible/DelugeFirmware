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

module;

#include "project/record_store.h"
#include "project/topology/ids.h"

/// @file
/// @brief What each recording pass began (a take, an overdub, playback) and the launch a clip took from the clip it
/// replaced, one record each: state the take follower follows on undo and redo, never saved.
export module deluge.project.takes;

import std.compat;

export namespace deluge::project {

/// @brief What a take record says began.
enum class TakeKind : std::uint8_t {
	Take,           ///< A clip's take began: undo aborts it and turns the clip off, redo turns it on again.
	Overdub,        ///< A pending overdub began recording: undo stops it and hands its launch back, redo turns it on.
	Playback,       ///< A tempoless take started playback: undo stops it, redo starts it again.
	LaunchHandOver, ///< A clip took the launch of the clip it replaced: undo gives it back, redo gives it again.
};

/// @brief A take record's key: what began, and the clip it began on (none for playback).
struct TakeKey {
	TakeKind kind{TakeKind::Take};
	ClipId clip{};
	auto operator<=>(const TakeKey&) const = default;
};

/// @brief What a clip plays as in the session and the views: what a launch hand-over takes from one clip to another.
struct ClipLaunchState {
	bool active_if_no_solo{false};
	bool soloing{false};
	std::uint8_t arm{0}; ///< The clip's arm state, as its engine enum's value (OFF, its first, by default).
	std::int32_t last_processed_pos{0};
	std::uint8_t launch_macros{0}; ///< The session macro slots that launch it, a bit each.
	bool current{false};           ///< The clip the clip views show.
	bool sync_scaling{false};      ///< The clip the song's tempo scales to.
	bool operator==(const ClipLaunchState&) const = default;
};

/// @brief One take record: the state "pass N began this". A clip's next take of the same kind overwrites it, so the
///        store holds a few records per clip at most. A clip let go of leaves its records until the next load, which
///        makes a song with none: clip ids are never used twice in a song, so no later clip finds them.
struct TakeMark {
	/// Counts up with each record of a key: the recording pass that made it (Take, Overdub, Playback), or the
	/// hand-over's own serial. A pair whose way back puts a lower serial back undoes what the key's later record began.
	std::uint32_t serial{0};
	ClipId from{};            ///< LaunchHandOver: the clip it took the launch of.
	ClipLaunchState launch{}; ///< LaunchHandOver: what it took.
	ClipLaunchState back{};   ///< LaunchHandOver: what the way back gives `from`.
	bool operator==(const TakeMark&) const = default;
};

/// @return Whether a change of a key's record from @p before to @p after takes back what @p before began: the record
///         gone, or an older one put back over it (an undo). Otherwise, with an @p after, it began something (a redo,
///         or a write); with neither, the change is none.
[[nodiscard]] constexpr bool takes_back(const TakeMark* before, const TakeMark* after) noexcept {
	return before != nullptr && (after == nullptr || after->serial < before->serial);
}

/// @brief Every take record, by key. Never saved: a song starts with none, a load makes a song with none.
using TakeStore = RecordStore<TakeKey, TakeMark>;

} // namespace deluge::project
