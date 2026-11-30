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

#include "model/clip/clip_instance_vector.h"
#include "model/topology/topology_snapshot.h"
#include "project/topology/ids.h"
#include "project/topology/topology.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <optional>
#include <span>
#include <utility>
#include <variant>

class Clip;
class Song;

namespace deluge::model {

/// @return The view of @p instance the render reads.
[[nodiscard]] inline InstanceView view_of(const ClipInstance& instance) noexcept {
	return {.id = instance.id.value_or(project::InstanceId{}),
	        .clip = instance.clip,
	        .pos = instance.pos,
	        .length = instance.length};
}

/// @brief Finds the clip a record names: how InstanceList resolves a record's ClipId when it reads the records.
using ClipResolver = Clip* (*)(const ::Song& song, project::ClipId clip);

/// @brief [audio] [interaction] One output's arrangement instances as both tiers read them: the published instance
///        table's track (clips resolved at its publish), or the track's records with each clip found as it is read
///        (a song with no table: one being loaded or saved while another is current). Sorted by position; read-only;
///        it holds no copy, so it lives no longer than the walk or the query that made it.
class InstanceList {
public:
	/// @brief Reads an instance table's track.
	/// @param views The track's instances, by position.
	explicit InstanceList(std::span<const InstanceView> views) noexcept : source_{views} {}
	/// @brief Reads a track's records.
	/// @param records The track's instances, by position.
	/// @param song    The song whose clips they name.
	/// @param resolve How a record's clip is found.
	InstanceList(std::span<const project::Instance> records, const ::Song& song, ClipResolver resolve) noexcept
	    : source_{Records{records, &song, resolve}} {}

	/// @return How many instances there are.
	[[nodiscard]] int32_t size() const noexcept {
		if (const Views* views = std::get_if<Views>(&source_)) {
			return static_cast<int32_t>(views->size());
		}
		return static_cast<int32_t>(std::get<Records>(source_).instances.size());
	}

	/// @return Whether there are none.
	[[nodiscard]] bool empty() const noexcept { return size() == 0; }

	/// @return The instance at @p index, which must be in range.
	[[nodiscard]] InstanceView operator[](int32_t index) const noexcept {
		if (const Views* views = std::get_if<Views>(&source_)) {
			return (*views)[static_cast<std::size_t>(index)];
		}
		const Records& records = std::get<Records>(source_);
		const project::Instance& instance = records.instances[static_cast<std::size_t>(index)];
		return {.id = instance.id,
		        .clip =
		            std::to_underlying(instance.clip) != 0 ? records.resolve(*records.song, instance.clip) : nullptr,
		        .pos = instance.pos,
		        .length = instance.length};
	}

	/// @return The index of the first instance starting at or after @p pos, or size().
	[[nodiscard]] int32_t first_at_or_after(int32_t pos) const noexcept {
		if (const Views* views = std::get_if<Views>(&source_)) {
			const auto at = std::ranges::lower_bound(*views, pos, {}, &InstanceView::pos);
			return static_cast<int32_t>(at - views->begin());
		}
		const std::span<const project::Instance> instances = std::get<Records>(source_).instances;
		const auto at = std::ranges::lower_bound(instances, pos, {}, &project::Instance::pos);
		return static_cast<int32_t>(at - instances.begin());
	}

	/// @return The index of the instance playing at @p pos (started at or before it and not yet ended), or nullopt.
	[[nodiscard]] std::optional<int32_t> playing_at(int32_t pos) const noexcept {
		const int32_t at = first_at_or_after(pos + 1) - 1;
		if (at < 0) {
			return std::nullopt;
		}
		const InstanceView view = (*this)[at];
		return view.pos + view.length > pos ? std::optional{at} : std::nullopt;
	}

	/// @return The index of the instance @p id, or nullopt.
	[[nodiscard]] std::optional<int32_t> index_of(project::InstanceId id) const noexcept {
		for (int32_t i = 0; i < size(); i++) {
			if ((*this)[i].id == id) {
				return i;
			}
		}
		return std::nullopt;
	}

	/// @return Whether it reads an instance table's track.
	[[nodiscard]] bool from_snapshot() const noexcept { return std::holds_alternative<Views>(source_); }

	/// @brief Walks the instances in position order, each read as by operator[].
	class Iterator {
	public:
		using value_type = InstanceView;
		using difference_type = std::ptrdiff_t;
		Iterator() = default;
		Iterator(const InstanceList* list, int32_t index) noexcept : list_{list}, index_{index} {}
		[[nodiscard]] InstanceView operator*() const noexcept { return (*list_)[index_]; }
		Iterator& operator++() noexcept {
			++index_;
			return *this;
		}
		Iterator operator++(int) noexcept {
			Iterator was = *this;
			++index_;
			return was;
		}
		[[nodiscard]] bool operator==(const Iterator& other) const noexcept { return index_ == other.index_; }

	private:
		const InstanceList* list_{nullptr};
		int32_t index_{0};
	};

	/// @return The first instance.
	[[nodiscard]] Iterator begin() const noexcept { return {this, 0}; }
	/// @return Past the last instance.
	[[nodiscard]] Iterator end() const noexcept { return {this, size()}; }

private:
	using Views = std::span<const InstanceView>;
	/// A track's records and how their clips are found.
	struct Records {
		std::span<const project::Instance> instances;
		const ::Song* song;
		ClipResolver resolve;
	};
	std::variant<Views, Records> source_;
};

} // namespace deluge::model
