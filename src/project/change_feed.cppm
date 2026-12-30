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
#include "project/capture_stores.h"
#include "project/captured_versions.h"

/// @file
/// @brief The one way the engine follows record changes: each committed write, undo or redo is delivered once, store by
/// store in CapturedStores order, to the follower the app set for that store.
export module deluge.project.change_feed;

import std.compat;
import deluge.base.contract;

namespace deluge::project::change_feed_detail {
/// @return How many stores @p list names.
template <class... Stores>
consteval std::size_t store_count(StoreList<Stores...> /*list*/) {
	return sizeof...(Stores);
}
} // namespace deluge::project::change_feed_detail

export namespace deluge::project {

/// @brief What made a change. The engine's followers act on restores alone while forward writes still make their own
///        follow-ups; the cause goes when the last of those has moved onto the feed.
enum class Cause : uint8_t {
	Write,   ///< A committed write: an edit, a gesture, a recording.
	Restore, ///< An undo or a redo.
};

/// @brief One delivered change: each record changed, with its version before and after.
class Change {
public:
	Change(const CapturedVersions& pairs, Cause cause) noexcept : pairs_{&pairs}, cause_{cause} {}
	/// @return Each record changed, with its version before (before) and after (after).
	[[nodiscard]] const CapturedVersions& pairs() const noexcept { return *pairs_; }
	[[nodiscard]] Cause cause() const noexcept { return cause_; }

private:
	const CapturedVersions* pairs_;
	Cause cause_;
};

/// @brief The followers of a song's record changes, one per captured store. Neither copied nor moved: its followers
///        are bound to the song they follow.
class ChangeFeed {
public:
	using Follower = base::function_ref<void(const Change& change)>;

	ChangeFeed() = default;
	~ChangeFeed() = default;
	ChangeFeed(const ChangeFeed&) = delete;
	ChangeFeed& operator=(const ChangeFeed&) = delete;
	ChangeFeed(ChangeFeed&&) = delete;
	ChangeFeed& operator=(ChangeFeed&&) = delete;

	/// @brief Store @p S's changes go to @p follower, which must outlive the feed. One per store: a second is a
	///        contract violation.
	template <capture_store S>
	void follow(Follower follower) {
		std::optional<Follower>& slot = followers_[capture_detail::IndexOf<S, CapturedStores>::value];
		contract::expects(!slot.has_value());
		slot.emplace(follower);
	}

	/// @brief Calls the follower of each store @p change holds pairs of, in store order. A store with none, or with no
	///        follower, is skipped.
	void deliver(const Change& change) const {
		std::size_t at = 0;
		for_each_store(CapturedStores{}, [&]<class S>(S /*store*/) {
			const std::optional<Follower>& follower = followers_[at++];
			if (follower && !change.pairs().template of<S>().empty()) {
				(*follower)(change);
			}
		});
	}

private:
	static constexpr std::size_t kStores = std::tuple_size_v<decltype(CapturedVersions::pairs)>;
	// follow() finds a store's slot by its place in CapturedStores, deliver() by walking them: the two must agree
	static_assert(kStores == change_feed_detail::store_count(CapturedStores{}));

	std::array<std::optional<Follower>, kStores> followers_{};
};

} // namespace deluge::project
