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
/// @brief How the song's settings reach the render: a part of the pass's row batch (model/note/row_publication.h), as
/// the topology snapshot and the track table are. The pass holds a part when the settings, the input tick scale, the
/// sync-scaling clip or the reverb sidechain's sync type changed; the batch stages it; the render takes it with the
/// batch at the top of a block. A song swap's incoming part is built at the arm and promoted at the swap.

#include "plugin/types/sync.h"
#include "project/shared.h"
#include "project/song_settings.h"

import std.compat;

class Song;

namespace deluge::model {

/// @brief The song's settings as the render reads them. Built on the interaction tier, immutable once handed over.
struct SettingsPart {
	/// The settings record's version, shared with the record: the render reads it, never the record.
	project::Shared<project::SongSettings> settings;
	/// Song::getInputTickScale() when the part was built: the sync-scaling clip's length, its factors of two removed.
	uint32_t input_tick_scale{3};
	/// The sync-scaling clip's id, or none.
	std::optional<uint32_t> sync_clip_id;
	/// The reverb sidechain's sync type: the interaction tier's own, which no record holds.
	plugin::SyncType reverb_sidechain_sync_type{plugin::SyncType::Even};
	/// The song it was built from: compared, never read.
	const ::Song* song{nullptr};

	/// @return Whether @p other holds the same version and the same derived values.
	[[nodiscard]] bool same_as(const SettingsPart& other) const noexcept {
		return settings.get() == other.settings.get() && input_tick_scale == other.input_tick_scale
		       && sync_clip_id == other.sync_clip_id && reverb_sidechain_sync_type == other.reverb_sidechain_sync_type
		       && song == other.song;
	}
};

/// @brief [interaction] Holds a part of @p song for the pass's batch when it differs from the newest one held, else
///        the published one. Out of memory, nothing is held: the next pass tries again.
void hold_settings(::Song& song) noexcept;

/// @return [interaction] Whether a part of @p song waits for its pass's batch.
[[nodiscard]] bool held_settings_for(const ::Song& song) noexcept;

/// @return [interaction] Whether the staged slot is free for @p song's batch: nothing staged, or @p song's. Another
///         song's incoming part waits there for its swap.
[[nodiscard]] bool settings_slot_free_for(const ::Song& song) noexcept;

/// @brief [interaction] Room for stage_held_settings().
/// @throws The allocator's exception when there is no room on the retire list.
void reserve_held_settings();

/// @brief [interaction] Stages the held part for the batch about to be staged. Room: reserve_held_settings().
/// @return Whether a part was held.
[[nodiscard]] bool stage_held_settings() noexcept;

/// @brief [audio], or [interaction] with the render held off: a batch carrying a part of @p song is taken, and the
///        part with it. One the slot cannot take is counted (host builds); the next pass stages it again.
void take_staged_settings(const ::Song& song) noexcept;

/// @brief [interaction] Withdraws a staged part whose batch was withdrawn.
void discard_staged_settings();

/// @brief [interaction] Lets the held part go.
void drop_held_settings() noexcept;

/// @brief [interaction] Lets a held part of a song other than @p song go: it is never staged with @p song's batch.
void drop_held_settings_not_of(const ::Song& song) noexcept;

/// @brief [interaction] Builds @p song's part into the incoming slot, for the swap that makes it current.
/// @throws The allocator's exception when there is no room.
void publish_incoming_settings(::Song& song);

/// @brief [audio] [interaction] At a swap making @p song current: its incoming part becomes the render's. Not taken
///        (none for @p song): the render keeps the one it has until the next pass's batch.
void promote_incoming_settings(const ::Song& song) noexcept;

/// @brief [interaction] Retires the incoming part: its song will not be swapped in.
void discard_incoming_settings();

/// @brief [interaction] Retires the part a take or a swap displaced, if any.
/// @throws The allocator's exception when there is no room on the retire list.
void retire_swapped_out_settings();

/// @brief [interaction] Withdraws the published part, retiring it: its song is going.
void clear_published_settings() noexcept;

/// @return [audio] [interaction] The published part when it is @p song's, else nullptr: what the render reads.
[[nodiscard]] const SettingsPart* played_settings(const ::Song& song) noexcept;

/// @return [interaction] The newest part of @p song: held, else staged, else published; nullptr when there is none.
[[nodiscard]] const SettingsPart* newest_settings(const ::Song& song) noexcept;

/// @return [audio] The settings a faulted render read of @p song's record reads: its published part's, else the
///         record's.
[[nodiscard]] const project::SongSettings& played_settings_record(const ::Song& song) noexcept;

/// @return [audio] [interaction] The incoming slot's part of @p song, a swap's, or nullptr.
[[nodiscard]] const SettingsPart* incoming_settings(const ::Song& song) noexcept;

} // namespace deluge::model
