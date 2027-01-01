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

#include "base/function_ref.h"
#include "project/containers.h"
#include "project/topology/ids.h"

/// @file
/// @brief How a store keeps alive what versions name: a count per key of the versions that retain it (a step's, while
/// the step lives), and the follower told when a key's last retain goes.
export module deluge.project.retains;

import std.compat;

export namespace deluge::project {

/// @brief A count per key of the retains on it. Its last release tells the released follower, which lets go of what
///        the key named. Neither copied nor moved: the retains, and the follower, are its song's.
template <class Key>
class RetainCounts {
public:
	using Released = base::function_ref<void(Key key)>;

	RetainCounts() = default;
	~RetainCounts() = default;
	RetainCounts(const RetainCounts&) = delete;
	RetainCounts& operator=(const RetainCounts&) = delete;
	RetainCounts(RetainCounts&&) = delete;
	RetainCounts& operator=(RetainCounts&&) = delete;

	/// @brief A key's last release calls @p released, which must outlive the table.
	void on_released(Released released) noexcept { released_.emplace(released); }

	/// @brief Room for @p more keys not yet retained: past it, retain() of as many allocates nothing.
	void reserve(std::size_t more) { counts_.reserve(counts_.size() + more); }

	/// @brief One retain on each of @p keys. All or none: no room throws, retaining none.
	void retain(std::span<const Key> keys) {
		reserve(keys.size()); // the one allocation: past it, nothing throws
		for (const Key key : keys) {
			if (const auto at = find(key); at != counts_.end()) {
				at->second++;
			}
			else {
				counts_.emplace_back(key, 1);
			}
		}
	}

	/// @brief Releases one retain on @p key; with the last, the released follower lets go of what it named. A key not
	///        retained is let go of already: nothing happens.
	void release(Key key) {
		const auto at = find(key);
		if (at == counts_.end() || --at->second > 0) {
			return;
		}
		counts_.erase(at);
		if (released_) {
			(*released_)(key);
		}
	}

	/// @return Whether a retain is on @p key.
	[[nodiscard]] bool retained(Key key) const noexcept {
		return std::ranges::contains(counts_, key, &std::pair<Key, int32_t>::first);
	}

	/// @brief Drops every retain, telling no follower: what they kept alive went another way (the song goes).
	void clear() noexcept { counts_.clear(); }

private:
	[[nodiscard]] auto find(Key key) { return std::ranges::find(counts_, key, &std::pair<Key, int32_t>::first); }

	model_vector<std::pair<Key, int32_t>> counts_;
	std::optional<Released> released_;
};

/// @brief A song's retains: on its drums, by drum id, on its tracks' outputs, by track id, and on its unlisted clips,
///        by clip id.
struct StoreRetains {
	RetainCounts<KitRowId> drums;
	RetainCounts<TrackId> tracks;
	RetainCounts<ClipId> clips;
};

} // namespace deluge::project
