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

#include "libdeluge/system.h"
#include "model/topology/instance_list.h"
#include "project/topology/ids.h"

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

class Output;
class Song;

namespace deluge::model {

/// @brief One track's arrangement instances as both tiers read them, each with its clip resolved.
struct TrackInstances {
	project::TrackId id{};           ///< The track's id: its output's.
	Output* runtime{nullptr};        ///< The output that plays them.
	std::vector<InstanceView> views; ///< Its instances, by position.
};

/// @brief Every track's arrangement instances, published whole. Immutable once built.
struct InstanceTable {
	std::vector<TrackInstances> tracks; ///< In the song's output order.
	const ::Song* song{nullptr};        ///< The song it was built from.

	/// @brief @p output's instances.
	/// @param output An output of the table's song.
	/// @return Its instances, or an empty span when the table has no track for it.
	[[nodiscard]] std::span<const InstanceView> of(const Output& output) const noexcept;

	/// @brief @p output's track.
	/// @param output An output.
	/// @return Its track, or nullptr when the table has none for it (an output that joined the list since).
	[[nodiscard]] const TrackInstances* find(const Output& output) const noexcept;

	/// @brief @p output's track, the search starting at @p cursor and leaving it past the track found: a walk over the
	///        outputs in list order finds each at once.
	/// @param output An output.
	/// @param cursor Where to start; moved past the track found.
	/// @return Its track, or nullptr.
	[[nodiscard]] const TrackInstances* find(const Output& output, std::size_t& cursor) const noexcept;
};

/// @brief [interaction] Builds @p song's table from its instance store and publishes it, retiring the one it replaces
///        through the engine's retire list. On a failure to allocate, the table is withdrawn: readers read the records.
///        Called at the end of the outermost InstanceOperation, at load, and when a retire takes an output or clip the
///        table may name.
/// @param song The current song.
void publish_instances(::Song& song) noexcept;

/// @brief [interaction] Withdraws the published table, retiring it: its song is going.
void clear_published_instances() noexcept;

/// @brief [audio] [interaction] The table published last.
/// @return The table, or nullptr when none is published.
[[nodiscard]] const InstanceTable* published_instances() noexcept;

/// @brief [audio] [interaction] The published table when it is @p song's.
/// @param song The song the caller reads.
/// @return The table, or nullptr.
[[nodiscard]] const InstanceTable* instances_table_of(const ::Song& song) noexcept;

/// @brief [interaction] A write to the arrangement's instances: holds the render off while it lives and, when the
///        outermost one ends, publishes the table before the render resumes, so the render never reads instances the
///        store no longer holds. Nested operations publish once, at the outermost end; a write to a song that is not
///        current (a load) publishes nothing. An operation spans the write only: never a clip's or output's deletion,
///        whose retire may wait on the render.
class InstanceOperation {
public:
	/// @brief Begins a write to @p song's instances.
	/// @param song The song whose instances change.
	explicit InstanceOperation(::Song& song);
	/// @brief Begins a write to @p song's instances; with no song (none current) it only holds the render off.
	/// @param song The song whose instances change, or nullptr.
	explicit InstanceOperation(::Song* song);
	~InstanceOperation();
	InstanceOperation(const InstanceOperation&) = delete;
	InstanceOperation& operator=(const InstanceOperation&) = delete;
	InstanceOperation(InstanceOperation&&) = delete;
	InstanceOperation& operator=(InstanceOperation&&) = delete;

private:
	AudioExcludedSection section_; ///< Released after the destructor's body has published.
	::Song* song_;
};

#ifdef DELUGE_HOST
/// What the instance shadow has seen.
struct InstanceShadowCounts {
	uint32_t agreed;     ///< Checks whose table matched the store.
	uint32_t mismatches; ///< Checks whose table differed: a write that did not publish.
	uint32_t publishes;  ///< Tables published.
};

/// @brief [audio] [interaction] Whether the published table holds @p song's instances: each output's track equal to
///        its instances, and an output the table has no track for holding none. Never follows a pointer from the
///        table: a clip is compared with the one its record names.
/// @param song The current song.
/// @return True when they agree, or when no table is the song's.
[[nodiscard]] bool instance_table_agrees(const ::Song& song) noexcept;

/// @brief [audio] [interaction] Counts whether the published table agrees with @p song's instance store (none
///        inside an InstanceOperation). The render checks at every block start; the interaction tier at every job's
///        end, before the job-end refresh republishes and would hide a write that did not publish.
/// @param song The current song.
void check_instance_shadow(const ::Song& song) noexcept;

/// @return The shadow's counts so far.
[[nodiscard]] InstanceShadowCounts instance_shadow_counts() noexcept;
#endif

} // namespace deluge::model
