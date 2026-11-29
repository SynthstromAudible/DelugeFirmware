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

#include <algorithm>
#include <cstdint>
#include <iterator>
#include <optional>
#include <span>
#include <variant>

namespace deluge::model {

/// @brief [audio] [interaction] One output's arrangement instances as the render reads them: a published snapshot
///        track's, or the output's instance list when no snapshot is current. Sorted by position; read-only; it holds
///        no copy, so it lives no longer than the walk that made it.
class InstanceList {
public:
	/// @brief Reads a snapshot track's instances.
	/// @param views The track's instances, by position.
	explicit InstanceList(std::span<const InstanceView> views) noexcept : source_{views} {}
	/// @brief Reads an output's instance list.
	/// @param list The output's instances, by position.
	explicit InstanceList(const ClipInstanceVector& list) noexcept : source_{&list} {}

	/// @return How many instances there are.
	[[nodiscard]] int32_t size() const noexcept {
		if (const Views* views = std::get_if<Views>(&source_)) {
			return static_cast<int32_t>(views->size());
		}
		return static_cast<int32_t>(std::ssize(*std::get<const ClipInstanceVector*>(source_)));
	}

	/// @return Whether there are none.
	[[nodiscard]] bool empty() const noexcept { return size() == 0; }

	/// @return The instance at @p index, which must be in range.
	[[nodiscard]] InstanceView operator[](int32_t index) const noexcept {
		if (const Views* views = std::get_if<Views>(&source_)) {
			return (*views)[static_cast<std::size_t>(index)];
		}
		const ClipInstance& instance = (*std::get<const ClipInstanceVector*>(source_))[index];
		return {.id = instance.id.value_or(project::InstanceId{}),
		        .clip = instance.clip,
		        .pos = instance.pos,
		        .length = instance.length};
	}

	/// @return The index of the first instance starting at or after @p pos, or size().
	[[nodiscard]] int32_t first_at_or_after(int32_t pos) const noexcept {
		if (const Views* views = std::get_if<Views>(&source_)) {
			const auto at = std::ranges::lower_bound(*views, pos, {}, &InstanceView::pos);
			return static_cast<int32_t>(at - views->begin());
		}
		return std::get<const ClipInstanceVector*>(source_)->firstAtOrAfter(pos);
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

	/// @return Whether it reads a snapshot track.
	[[nodiscard]] bool from_snapshot() const noexcept { return std::holds_alternative<Views>(source_); }

private:
	using Views = std::span<const InstanceView>;
	std::variant<Views, const ClipInstanceVector*> source_;
};

/// @return The view of @p instance the render reads.
[[nodiscard]] inline InstanceView view_of(const ClipInstance& instance) noexcept {
	return {.id = instance.id.value_or(project::InstanceId{}),
	        .clip = instance.clip,
	        .pos = instance.pos,
	        .length = instance.length};
}

} // namespace deluge::model
