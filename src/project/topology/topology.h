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

import std.compat;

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

/// @brief The song's tracks' order, by id.
using TrackOrder = model_vector<TrackId>;

/// @brief The song's topology: its tracks in order, its session and arrangement-only clip lists, and each clip's track.
class Topology {
public:
	/// @brief What runs before a track is written or restored, with the version it holds (none for a track not yet
	///        held): a capture frame (version_capture.h) keeps it, so the write's copy leaves it as it was.
	struct TrackNoted {
		void (*note)(const TrackId& id, const Shared<Track>& before, void* context){nullptr};
		void* context{nullptr};
	};
	/// @brief @p noted runs before each track write and restore. A copy of the topology carries none.
	/// @return The hook it replaces.
	TrackNoted on_track_noted(TrackNoted noted) noexcept { return std::exchange(noted_.hook, noted); }

	/// @brief What runs before the order is written or restored, with the version it holds.
	struct OrderNoted {
		void (*note)(const std::monostate& key, const Shared<TrackOrder>& before, void* context){nullptr};
		void* context{nullptr};
	};
	/// @brief @p noted runs before each order write and restore. A copy of the topology carries none.
	/// @return The hook it replaces.
	OrderNoted on_order_noted(OrderNoted noted) noexcept { return std::exchange(order_noted_.hook, noted); }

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
	DELUGE_UNNOTED_ENTRY [[nodiscard]] std::optional<RecordWriter<Track>> write_track(TrackId id);
	/// @brief As write_track() above, the version it replaces noted first by @p by.
	[[nodiscard]] std::optional<RecordWriter<Track>> write_track(TrackId id, const TrackNoted& by);

	/// @brief The track @p id holds @p version: appended last when the topology has none, erased when the version is
	///        empty. The order record follows, unnoted; the order's own restore (restore_order), after the tracks',
	///        puts every track in place.
	/// @param id A track's id.
	/// @param version The version to hold, or none.
	DELUGE_UNNOTED_ENTRY void restore_track(TrackId id, Shared<Track> version);
	/// @brief As restore_track() above, the version it replaces noted first by @p by.
	void restore_track(TrackId id, Shared<Track> version, const TrackNoted& by);

	/// @brief The tracks' order as it stands: a version a copy of the topology, or an undo, keeps while it is written.
	/// @return The version.
	[[nodiscard]] Shared<TrackOrder> order_version() const { return order_.version(); }

	/// @brief The order record holds @p version, and the tracks are sorted to it. A track the version omits keeps its
	///        place among the others, after every track it names.
	/// @param version The order to hold; every id it names is a track of the topology.
	DELUGE_UNNOTED_ENTRY void restore_order(Shared<TrackOrder> version);
	/// @brief As restore_order() above, the version it replaces noted first by @p by.
	void restore_order(Shared<TrackOrder> version, const OrderNoted& by);

	/// @brief Adds @p track at @p place in order, noting the track (held by none before) and the order.
	/// @param track The track; no other track of the topology has its id.
	/// @param place Its index in order; past the end puts it last.
	/// @return The new track's writer.
	DELUGE_UNNOTED_ENTRY RecordWriter<Track> add_track(Track track, std::size_t place);
	/// @brief As add_track() above, the track noted by @p by and the order by @p order_by.
	RecordWriter<Track> add_track(Track track, std::size_t place, const TrackNoted& by, const OrderNoted& order_by);

	/// @brief Appends @p track, last in order (add_track(track, track_count())).
	DELUGE_UNNOTED_ENTRY RecordWriter<Track> add_track(Track track) {
		return add_track(std::move(track), track_count(), noted_.hook, order_noted_.hook);
	}
	/// @brief As add_track(track) above, the track noted by @p by and the order by @p order_by.
	RecordWriter<Track> add_track(Track track, const TrackNoted& by, const OrderNoted& order_by) {
		return add_track(std::move(track), track_count(), by, order_by);
	}

	/// @brief Erases the track @p id and its place in order, noting both; nothing when the topology has no such track.
	/// @param id A track's id.
	DELUGE_UNNOTED_ENTRY void remove_track(TrackId id);
	/// @brief As remove_track() above, the track noted by @p by and the order by @p order_by.
	void remove_track(TrackId id, const TrackNoted& by, const OrderNoted& order_by);

	/// @brief Moves the track @p id to @p place in order, noting the order; nothing when the topology has no such
	///        track.
	/// @param id A track's id.
	/// @param place Its new index in order; past the end puts it last.
	DELUGE_UNNOTED_ENTRY void move_track(TrackId id, std::size_t place);
	/// @brief As move_track() above, the order noted by @p order_by.
	void move_track(TrackId id, std::size_t place, const OrderNoted& order_by);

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

	/// @brief Takes @p other's tracks, their order, clip lists and clips, unnoted; a track of @p other's equal to the
	///        one this topology holds keeps the version held. This topology keeps minting above every instance, note
	///        row and clip id it has held, @p other's included.
	/// @param other The lists to take.
	void assign_lists(Topology&& other);

	/// @brief Whether two topologies hold the same tracks, clip lists and clips.
	/// @param other The topology to compare with.
	/// @return True when they are the same.
	[[nodiscard]] bool operator==(const Topology& other) const;

private:
	/// @brief Runs @p by for @p id holding @p before.
	static void note(TrackId id, const Shared<Track>& before, const TrackNoted& by);
	/// @brief Runs @p by with the version the order holds.
	void note_order(const OrderNoted& by) const;
	/// @brief The order record names the tracks' ids in the order they stand, written unnoted.
	void write_order_unnoted();

	model_vector<Record<Track>> tracks_;                   ///< in order
	Record<TrackOrder> order_{Shared<TrackOrder>::make()}; ///< the ids of tracks_, in their order
	OwnHook<TrackNoted> noted_;
	OwnHook<OrderNoted> order_noted_;
	uint32_t next_instance_{1};
	uint32_t next_note_row_{1};
	uint32_t next_clip_{1};
};

} // namespace deluge::project
