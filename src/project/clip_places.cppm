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

#include "project/containers.h"
#include "project/record_store.h"
#include "project/shared.h"
#include "project/topology/ids.h"
#include "project/unrecorded.h"

/// @file
/// @brief Each clip's place in the song: its list, its order in that list and its track, one record per clip. A clip is
/// in the model exactly while it has a place.
export module deluge.project.clip_places;

import std.compat;
import deluge.base.contract;

namespace deluge::project {

/// Respaces of every song's lists since the program began (clip_ranks_respaced).
std::uint32_t g_ranks_respaced = 0; // NOLINT(cppcoreguidelines-avoid-non-const-global-variables): a diagnostic count

} // namespace deluge::project

export namespace deluge::project {

/// @brief [interaction] How many times any song's clip list was respaced: each is a place write behind the records that
///        an older step holding a moved clip's place then refuses to undo. A diagnostic, read by the scenes' audit.
[[nodiscard]] inline std::uint32_t clip_ranks_respaced() noexcept {
	return g_ranks_respaced;
}

/// @brief Which of the song's clip lists.
enum class ClipList : std::uint8_t {
	Session,         ///< the clips the grid shows and launches
	ArrangementOnly, ///< the clips only arrangement instances play
};

/// @brief A clip's order key within its list. Sparse: a place written between two clips leaves both as they are, so
///        two steps that place different clips never hold the same record.
using ClipRank = std::uint64_t;

/// @brief The distance between ranks a load or a respace leaves.
inline constexpr ClipRank kRankSpacing = ClipRank{1} << 32U;

/// @brief The first rank a load or a respace gives, mid-range: a clip placed first or last takes a rank kRankSpacing
///        past its neighbour, so only a clip placed between two others ever narrows a gap (a take's clips, handed in
///        at the front of the arrangement-only list with no step to note a respace, never force one).
inline constexpr ClipRank kRankBase = ClipRank{1} << 63U;

/// @brief Where a clip is: its list, its order there and its track. The session macros that launch it are the macro
///        table's (SessionMacros).
struct ClipPlace {
	ClipList list{ClipList::Session};
	ClipRank rank{0};
	TrackId track{};
	bool operator==(const ClipPlace&) const = default;
};

/// @brief Every clip's place, by clip id, with each list's clips in order. A copy shares every record (a trial copy
///        costs counts). The ordered lists are rebuilt after each write and restore, on the interaction tier.
class ClipPlaces {
public:
	using Store = RecordStore<ClipId, ClipPlace>;
	/// @brief What runs before a place is written, restored or erased, with the version it holds.
	using Noted = Store::Noted;

	/// @return The session list's clips, in order. Valid until the next write or restore.
	[[nodiscard]] std::span<const ClipId> session() const noexcept { return session_; }
	/// @return The arrangement-only list's clips, in order. Valid until the next write or restore.
	[[nodiscard]] std::span<const ClipId> arrangement_only() const noexcept { return arrangement_only_; }
	/// @return @p list's clips, in order.
	[[nodiscard]] std::span<const ClipId> list(ClipList list) const noexcept {
		return list == ClipList::Session ? session() : arrangement_only();
	}

	/// @return @p clip's place, to read, or nullptr for a clip the model does not hold.
	[[nodiscard]] const ClipPlace* find(ClipId clip) const { return places_.find(clip); }
	/// @return Whether the model holds @p clip.
	[[nodiscard]] bool holds(ClipId clip) const { return places_.contains(clip); }
	/// @return @p clip's track, or nullopt for a clip the model does not hold.
	[[nodiscard]] std::optional<TrackId> track_of(ClipId clip) const {
		const ClipPlace* place = find(clip);
		return place != nullptr ? std::optional{place->track} : std::nullopt;
	}
	/// @return @p clip's index in its own list, or nullopt for a clip the model does not hold.
	[[nodiscard]] std::optional<std::int32_t> index_of(ClipId clip) const {
		const ClipPlace* place = find(clip);
		if (place == nullptr) {
			return std::nullopt;
		}
		const std::span<const ClipId> in = list(place->list);
		return static_cast<std::int32_t>(std::ranges::find(in, clip) - in.begin());
	}
	/// @return @p clip's place as it stands, shared; none for a clip the model does not hold.
	[[nodiscard]] Shared<ClipPlace> version(ClipId clip) const { return places_.version(clip); }
	/// @return How many clips the model holds.
	[[nodiscard]] std::size_t size() const { return places_.size(); }

	/// @brief Places @p clip at @p index (clamped) of @p list, on @p track: made where the model lacks it, moved where
	///        it has it. Where no rank is free at @p index the list is respaced first. Noted by @p by: the clip, and
	///        each clip a respace moves.
	void place(ClipId clip, ClipList list, std::int32_t index, TrackId track, const Noted& by) {
		std::optional<ClipRank> at = free_rank(list, clip, index);
		if (!at) {
			respace(list, clip, by);
			at = free_rank(list, clip, index);
		}
		// a respaced list leaves kRankSpacing between every two clips, so a rank is always free there
		contract::ensures(at.has_value());
		*places_.write(clip, by) = ClipPlace{.list = list, .rank = at.value_or(0), .track = track};
		changed(clip);
	}

	/// @brief @p clip's track is @p track; nothing for a clip the model does not hold. Noted by @p by.
	void set_track(ClipId clip, TrackId track, const Noted& by) {
		if (ClipPlace* place = places_.writable(clip, by); place != nullptr) {
			place->track = track;
			note_written(clip);
		}
	}

	/// @brief The model no longer holds @p clip. Noted by @p by.
	void erase(ClipId clip, const Noted& by) {
		if (!places_.contains(clip)) {
			return;
		}
		places_.erase(clip, by);
		changed(clip);
	}

	/// @brief @p clip's place is @p version; none takes the clip out of the model. Noted by @p by.
	void restore(ClipId clip, Shared<ClipPlace> version, const Noted& by) {
		places_.restore(clip, std::move(version), by);
		changed(clip);
	}

	/// @brief A load's lists, whole: every place replaced, the lists' clips ranked kRankSpacing apart in order, each
	///        clip's track as @p track gives it. Unnoted: no step holds a load.
	template <std::invocable<ClipId> Track>
	requires std::convertible_to<std::invoke_result_t<Track&, ClipId>, TrackId>
	void adopt_loaded(std::span<const ClipId> session, std::span<const ClipId> arrangement_only, Track track,
	                  Unrecorded /*unrecorded*/) {
		for (const auto& [clip, place] : places_) {
			note_written(clip);
		}
		places_ = Store{};
		const auto adopt = [&](std::span<const ClipId> clips, ClipList list) {
			ClipRank rank = kRankBase - kRankSpacing;
			for (const ClipId clip : clips) {
				rank += kRankSpacing;
				*places_.write(clip, kUnrecorded) = ClipPlace{.list = list, .rank = rank, .track = track(clip)};
				note_written(clip);
			}
		};
		adopt(session, ClipList::Session);
		adopt(arrangement_only, ClipList::ArrangementOnly);
		rebuild_lists();
	}

	/// @return Each clip whose place a write or a restore changed (made, moved, erased or put back) since this was last
	///         asked, once each, in id order; none until the next. The engine's lists follow those clips.
	[[nodiscard]] model_vector<ClipId> take_written() {
		std::ranges::sort(written_);
		const auto [end, last] = std::ranges::unique(written_);
		written_.erase(end, last);
		return std::exchange(written_, {});
	}

	/// @return How many times a list was respaced: a measure of how often two clips were placed with no rank between.
	[[nodiscard]] std::uint32_t respaced() const noexcept { return respaced_; }

	/// @return Whether the two hold the same clips, in the same places.
	[[nodiscard]] bool operator==(const ClipPlaces& other) const {
		return session_ == other.session_ && arrangement_only_ == other.arrangement_only_
		       && std::ranges::equal(places_, other.places_, [](const auto& a, const auto& b) {
			          return a.first == b.first && a.second == b.second;
		          });
	}

private:
	/// @return The rank free at @p index of @p list with @p clip left out, or nullopt where none is between its
	///         neighbours.
	[[nodiscard]] std::optional<ClipRank> free_rank(ClipList list, ClipId clip, std::int32_t index) const {
		std::vector<ClipRank> ranks;
		for (const ClipId other : this->list(list)) {
			if (other != clip) {
				ranks.push_back(find(other)->rank);
			}
		}
		const std::size_t at =
		    static_cast<std::size_t>(std::clamp<std::int32_t>(index, 0, static_cast<std::int32_t>(ranks.size())));
		if (ranks.empty()) {
			return kRankBase;
		}
		// Past either end, a rank kRankSpacing beyond the end clip's (as near the range's end as there is room for)
		constexpr ClipRank kTop = std::numeric_limits<ClipRank>::max();
		ClipRank high = kTop;
		if (at < ranks.size()) {
			high = ranks[at];
		}
		else if (ranks.back() <= kTop - (2 * kRankSpacing)) {
			high = ranks.back() + (2 * kRankSpacing);
		}
		ClipRank low = 0;
		if (at > 0) {
			low = ranks[at - 1];
		}
		else if (high >= 2 * kRankSpacing) {
			low = high - (2 * kRankSpacing);
		}
		const ClipRank mid = low + ((high - low) / 2);
		if (mid == low || mid == high) {
			return std::nullopt;
		}
		return mid;
	}

	/// @brief Gives @p list's clips, @p clip left out, ranks kRankSpacing apart in their order, each noted by @p by.
	void respace(ClipList list, ClipId clip, const Noted& by) {
		const std::vector<ClipId> clips{this->list(list).begin(), this->list(list).end()};
		ClipRank rank = kRankBase - kRankSpacing;
		for (const ClipId other : clips) {
			if (other == clip) {
				continue;
			}
			rank += kRankSpacing;
			if (ClipPlace* place = places_.writable(other, by); place != nullptr) {
				place->rank = rank;
			}
		}
		++respaced_;
		++g_ranks_respaced;
		rebuild_lists();
	}

	/// @brief @p clip's place changed: the lists are rebuilt, and the clip noted for take_written().
	void changed(ClipId clip) {
		rebuild_lists();
		note_written(clip);
	}

	void note_written(ClipId clip) { written_.push_back(clip); }

	/// @brief The lists are rebuilt from the places.
	void rebuild_lists() {
		struct Entry {
			ClipList list;
			ClipRank rank;
			ClipId clip;
		};
		std::vector<Entry> entries;
		entries.reserve(places_.size());
		for (const auto& [clip, place] : places_) {
			entries.push_back({.list = place.list, .rank = place.rank, .clip = clip});
		}
		std::ranges::sort(entries, {},
		                  [](const Entry& entry) { return std::tuple{entry.list, entry.rank, entry.clip}; });
		session_.clear();
		arrangement_only_.clear();
		for (const Entry& entry : entries) {
			(entry.list == ClipList::Session ? session_ : arrangement_only_).push_back(entry.clip);
		}
	}

	Store places_;
	model_vector<ClipId> session_;          ///< the session list, in order
	model_vector<ClipId> arrangement_only_; ///< the arrangement-only list, in order
	model_vector<ClipId> written_;          ///< the clips take_written() names next, repeats allowed
	std::uint32_t respaced_{0};
};

} // namespace deluge::project
