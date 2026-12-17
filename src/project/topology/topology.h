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

#include "project/containers.h"
#include "project/parts.h"
#include "project/record_store.h"
#include "project/shared.h"
#include "project/topology/ids.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <ranges>
#include <tuple>
#include <utility>

namespace deluge::project {

/// @brief What a track plays.
enum class DeviceKind : uint8_t {
	SYNTH,
	KIT,
	MIDI_OUT,
	CV_OUT,
	CLIP_PLAYER, ///< an audio track's clips
};

/// @brief One placement of a clip in a track's arrangement.
struct Instance {
	InstanceId id{};
	ClipId clip{};
	int32_t pos{0};
	int32_t length{0};
	bool operator==(const Instance&) const = default;
};

/// @brief A kit's row. Its payload is the drum store's record with the same id.
struct KitRow {
	KitRowId id{};
	bool operator==(const KitRow&) const = default;
};

/// @brief A kit device's rows, in order.
struct Kit {
	model_vector<KitRow> rows;
	bool operator==(const Kit&) const = default;
};

/// @brief A track's device. Its payload is the output store's record with the track's id.
struct Device {
	DeviceKind kind{DeviceKind::SYNTH};
	std::optional<Kit> kit; ///< present exactly when kind is KIT
	bool operator==(const Device&) const = default;
	/// @return The heap its kit's rows take.
	[[nodiscard]] std::size_t heap_bytes() const noexcept { return kit ? kit->rows.size() * sizeof(KitRow) : 0; }
};

/// @brief A track: its device and its arrangement instances, sorted by position.
struct Track {
	TrackId id{};
	Device device;
	KeyedList<Instance, &Instance::id, &Instance::pos> instances;

	auto parts() { return std::tie(id, device, instances); }
	[[nodiscard]] auto parts() const { return std::tie(id, device, instances); }
	bool operator==(const Track&) const = default;

	/// @return Whether no two of @p track's instances overlap (restore3 refuses an undo that leaves two overlapping).
	friend bool validate(const Track& track) {
		return std::ranges::adjacent_find(track.instances,
		                                  [](const Instance& a, const Instance& b) { return a.pos + a.length > b.pos; })
		       == track.instances.end();
	}
};

static_assert(parts_cover<Track>(), "every member of Track is in its parts()");

/// @brief A clip's place: the track it belongs to.
struct TopologyClip {
	ClipId id{};
	TrackId track{};
	bool operator==(const TopologyClip&) const = default;
};

/// @brief The song's topology: its tracks in order, its session and arrangement-only clip lists, and each clip's track.
class Topology {
public:
	model_vector<ClipId> session_clips;          ///< in order
	model_vector<ClipId> arrangement_only_clips; ///< in order
	model_map<ClipId, TopologyClip> clips;       ///< every clip of either list

	/// @brief The track @p id, to read.
	/// @param id A track's id.
	/// @return The track, or nullptr when the topology has none with that id. Valid until the track is next written.
	[[nodiscard]] const Track* track(TrackId id) const;

	/// @return The tracks in order, to read, as `const Track&`.
	[[nodiscard]] auto tracks() const {
		return tracks_ | std::views::transform([](const Record<Track>& track) -> const Track& { return *track.get(); });
	}

	/// @return How many tracks the topology holds.
	[[nodiscard]] std::size_t track_count() const { return tracks_.size(); }

	/// @brief The track @p id as it stands: a version a copy of the topology, or an undo, keeps while it is written.
	/// @param id A track's id.
	/// @return The version, or an empty one when the topology has no such track.
	[[nodiscard]] Shared<Track> track_version(TrackId id) const;

	/// @brief The track @p id, to write: copied first while a version of it is held elsewhere.
	/// @param id A track's id.
	/// @return The track's writer, or nullopt when the topology has none with that id.
	[[nodiscard]] std::optional<RecordWriter<Track>> write_track(TrackId id);

	/// @brief The track @p id holds @p version: appended last when the topology has none, erased when the version is
	///        empty.
	/// @param id A track's id.
	/// @param version The version to hold, or none.
	void restore_track(TrackId id, Shared<Track> version);

	/// @brief What runs before a track is written or restored, with the version it holds (none for a track not yet
	///        held): a capture frame (version_capture.h) keeps it, so the write's copy leaves it as it was.
	struct TrackNoted {
		void (*note)(TrackId id, const Shared<Track>& before, void* context){nullptr};
		void* context{nullptr};
	};
	/// @brief @p noted runs before each track write and restore. A copy of the topology carries none.
	/// @return The hook it replaces.
	TrackNoted on_track_noted(TrackNoted noted) noexcept { return std::exchange(noted_.hook, noted); }

	/// @brief Appends @p track, last in order.
	/// @param track The track; no other track of the topology has its id.
	/// @return The new track's writer.
	RecordWriter<Track> add_track(Track track);

	/// @brief The track a clip belongs to.
	/// @param clip A clip's id.
	/// @return The track's id, or nullopt for a clip the topology does not hold.
	[[nodiscard]] std::optional<TrackId> track_of(ClipId clip) const;

	/// @brief A new instance id, never handed out before by this topology.
	/// @return The id.
	[[nodiscard]] InstanceId mint_instance();

	/// @brief A new clip row id, never handed out before by this topology.
	/// @return The id.
	[[nodiscard]] NoteRowId mint_note_row();

	/// @brief A new clip id, never handed out before by this topology.
	/// @return The id.
	[[nodiscard]] ClipId mint_clip();

	/// @brief Notes @p id as held (a loaded clip's, which keeps its file's id), so mint_clip mints above it.
	/// @param id A clip's id.
	void note_clip_id(ClipId id);

	/// @brief Takes @p other's tracks, clip lists and clips; a track of @p other's equal to the one this topology holds
	///        keeps the version held. This topology keeps minting above every instance, note row and clip id it has
	///        held, @p other's included.
	/// @param other The lists to take.
	void assign_lists(Topology&& other);

	/// @brief Whether two topologies hold the same tracks, clip lists and clips.
	/// @param other The topology to compare with.
	/// @return True when they are the same.
	[[nodiscard]] bool operator==(const Topology& other) const;

private:
	/// @brief Runs the note hook for @p id holding @p before.
	void note(TrackId id, const Shared<Track>& before) const;

	model_vector<Record<Track>> tracks_; ///< in order
	OwnHook<TrackNoted> noted_;
	uint32_t next_instance_{1};
	uint32_t next_note_row_{1};
	uint32_t next_clip_{1};
};

} // namespace deluge::project
