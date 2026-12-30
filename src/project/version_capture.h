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
/// @brief The capture frame: while it is open, each record of a captured store (capture_stores.h) that a recorded
/// write replaces is noted with the version it held, so an undo step can hold the pair (before, after) and put back
/// what the step changed (parts.h, restore3).

#include "project/capture_stores.h"
#include "project/containers.h"
#include "project/lane_write_scope.h"
#include "project/shared.h"

import std.compat;

namespace deluge::project {

class Song;

/// @brief One record's version before a step and after it. An empty before: the step made it; an empty after: the
/// step erased it.
template <class Key, class T>
struct VersionPair {
	Key key;
	Shared<T> before;
	Shared<T> after;
};

/// @brief The pairs of store @p S's records.
template <class S>
using PairsOf = model_vector<VersionPair<typename S::Key, typename S::Record>>;

namespace capture_detail {

/// @brief The position of @p S in @p List.
template <class S, class List>
struct IndexOf;
template <class S, class... Rest>
struct IndexOf<S, StoreList<S, Rest...>> : std::integral_constant<std::size_t, 0> {};
template <class S, class First, class... Rest>
struct IndexOf<S, StoreList<First, Rest...>>
    : std::integral_constant<std::size_t, 1 + IndexOf<S, StoreList<Rest...>>::value> {};

template <class List>
struct PairTuple;
template <class... S>
struct PairTuple<StoreList<S...>> {
	using type = std::tuple<PairsOf<S>...>;
};

/// @return Whether the write under way is one a step records.
[[nodiscard]] inline bool recorded_write() {
	const std::optional<LaneWrite> kind = current_lane_write();
	return kind == LaneWrite::Edit || kind == LaneWrite::RecordingCommit;
}

/// @brief The hook of the innermost open frame that keeps store @p S's versions, and the model it notes; none (a null
///        model) where no such frame is open.
template <class S>
struct KeptHook {
	Song* model{};
	S::Noted hook{};
};
/// @return The innermost keeping frame's hook for store @p S (KeptHook).
template <class S>
[[nodiscard]] inline KeptHook<S>& kept_hook() {
	static constinit KeptHook<S> kept{};
	return kept;
}
template <class List>
struct KeptTuple;
template <class... S>
struct KeptTuple<StoreList<S...>> {
	using type = std::tuple<KeptHook<S>...>;
};
/// @return How many capture frames are open, any store list's.
[[nodiscard]] inline int& open_frames() {
	static int open = 0;
	return open;
}

} // namespace capture_detail

/// @return Whether a capture frame is open: a write made now is noted by it (or shielded from an outer one).
[[nodiscard]] inline bool capture_open() {
	return capture_detail::open_frames() > 0;
}

/// @return Whether a frame that keeps store @p S's versions is open over @p model, whatever shields stand inside it.
template <class S>
[[nodiscard]] bool kept_open(const Song& model) {
	return capture_detail::kept_hook<S>().model == &model;
}

/// @brief The records a step replaced, each as its pair of versions, store by store of @p List.
template <class List>
struct BasicCapturedVersions {
	capture_detail::PairTuple<List>::type pairs;

	/// @return Store @p S's pairs.
	template <class S>
	[[nodiscard]] PairsOf<S>& of() {
		return std::get<capture_detail::IndexOf<S, List>::value>(pairs);
	}
	template <class S>
	[[nodiscard]] const PairsOf<S>& of() const {
		return std::get<capture_detail::IndexOf<S, List>::value>(pairs);
	}
	/// @return Whether the step replaced no record.
	[[nodiscard]] bool empty() const {
		return std::apply([](const auto&... each) { return (each.empty() && ...); }, pairs);
	}
};

/// @brief The records a song's step replaced: a struct of its own, so a header can declare it ahead.
struct CapturedVersions : BasicCapturedVersions<CapturedStores> {};

/// @brief Calls @p visit with a default-made store tag for each store of @p List, in order: `visit(S{})`.
template <class... S, class Visit>
void for_each_store(StoreList<S...> /*list*/, const Visit& visit) {
	(visit(S{}), ...);
}

/// @brief While open, notes the version each record of @p List's stores held before its first write, restore or erase
/// under a recorded write (LaneWrite::Edit or LaneWrite::RecordingCommit). Frames nest; the innermost one notes. A copy
/// of the model (a trial) is not noted. @p Taken is what take() returns: a BasicCapturedVersions<List> or a struct
/// made from one.
template <class List, class Taken = BasicCapturedVersions<List>>
class BasicVersionCapture {
public:
	/// @brief Whether the frame keeps what it notes, or only shields an outer frame from the writes made in it.
	enum class Keeps : uint8_t { Versions, Nothing };

	explicit BasicVersionCapture(Song& model, Keeps keeps = Keeps::Versions) : model_{model} {
		++capture_detail::open_frames();
		for_each_store(List{}, [&]<class S>(S /*store*/) {
			typename S::Noted hook{.note = keeps == Keeps::Versions ? &note<S> : &ignore<S>, .context = this};
			if constexpr (requires { hook.wants; }) {
				hook.wants = keeps == Keeps::Versions ? &wants<S> : &wants_none<S>;
			}
			std::get<capture_detail::IndexOf<S, List>::value>(outer_) = S::on_noted(model_, hook);
			capture_detail::KeptHook<S>& kept = capture_detail::kept_hook<S>();
			std::get<capture_detail::IndexOf<S, List>::value>(kept_outer_) = kept;
			if (keeps == Keeps::Versions) {
				kept = {.model = &model_, .hook = hook};
			}
		});
	}
	~BasicVersionCapture() {
		for_each_store(List{}, [&]<class S>(S /*store*/) {
			(void)S::on_noted(model_, std::get<capture_detail::IndexOf<S, List>::value>(outer_));
			capture_detail::kept_hook<S>() = std::get<capture_detail::IndexOf<S, List>::value>(kept_outer_);
		});
		--capture_detail::open_frames();
	}
	BasicVersionCapture(const BasicVersionCapture&) = delete;
	BasicVersionCapture& operator=(const BasicVersionCapture&) = delete;
	BasicVersionCapture(BasicVersionCapture&&) = delete;
	BasicVersionCapture& operator=(BasicVersionCapture&&) = delete;

	/// @return Whether @p a and @p b are one record's same version: by S::same() where the store says what more than
	///         the value its other records judge by (a lane's node-state id), else by value.
	template <class S>
	[[nodiscard]] static bool same_record(const S::Record& a, const S::Record& b) {
		if constexpr (requires { S::same(a, b); }) {
			return S::same(a, b);
		}
		else {
			return a == b;
		}
	}

	/// @return Each record noted since the frame opened (or since the last take), with its version as it stands now;
	///         a record that holds the version it held before, or a copy of it (same_record()), is left out: a step it
	///         opened would undo nothing. The frame then notes afresh.
	[[nodiscard]] Taken take() {
		for_each_store(List{}, [&]<class S>(S /*store*/) {
			PairsOf<S>& pairs = noted_.template of<S>();
			for (auto& pair : pairs) {
				pair.after = S::live(model_, pair.key);
			}
			std::erase_if(pairs, [](const auto& pair) {
				return pair.before == pair.after
				       || (pair.before && pair.after && same_record<S>(*pair.before, *pair.after));
			});
		});
		return std::exchange(noted_, Taken{});
	}

private:
	template <class List2>
	struct Hooks;
	template <class... S>
	struct Hooks<StoreList<S...>> {
		using type = std::tuple<typename S::Noted...>;
	};

	/// @brief Notes @p key's @p before in the frame, unless it is already noted or the write is not recorded.
	template <class S>
	static void note(const S::Key& key, const Shared<typename S::Record>& before, void* frame) {
		if (!capture_detail::recorded_write()) {
			return;
		}
		PairsOf<S>& pairs = static_cast<BasicVersionCapture*>(frame)->noted_.template of<S>();
		if (std::ranges::any_of(pairs, [&](const auto& pair) { return pair.key == key; })) {
			return;
		}
		pairs.push_back({.key = key, .before = before, .after = {}});
	}
	/// @brief Notes nothing: a shielding frame's hook.
	template <class S>
	static void ignore(const S::Key& /*key*/, const Shared<typename S::Record>& /*before*/, void* /*frame*/) {}
	/// @return Whether note() keeps @p key: the write is recorded and @p key is not noted yet.
	template <class S>
	static bool wants(const S::Key& key, void* frame) {
		if (!capture_detail::recorded_write()) {
			return false;
		}
		const PairsOf<S>& pairs = static_cast<BasicVersionCapture*>(frame)->noted_.template of<S>();
		return std::ranges::none_of(pairs, [&](const auto& pair) { return pair.key == key; });
	}
	/// @return False: a shielding frame keeps nothing.
	template <class S>
	static bool wants_none(const S::Key& /*key*/, void* /*frame*/) {
		return false;
	}

	Song& model_;
	Taken noted_;
	Hooks<List>::type outer_;
	capture_detail::KeptTuple<List>::type kept_outer_; ///< The keeping frames' hooks this one stands inside
};

/// @brief A song's capture frame.
using VersionCapture = BasicVersionCapture<CapturedStores, CapturedVersions>;

/// @brief For its life, the writes to stores @p S are noted by no frame: an edit whose own inverse undoes them, or that
///        keeps them past its undo, writes them under one while its other records stay in its step.
template <capture_store... S>
class ShieldedStores {
public:
	explicit ShieldedStores(Song& model) : model_{model}, outer_{S::on_noted(model, shield<S>())...} {}
	~ShieldedStores() {
		std::apply([&](const S::Noted&... outer) { ((void)S::on_noted(model_, outer), ...); }, outer_);
	}
	ShieldedStores(const ShieldedStores&) = delete;
	ShieldedStores& operator=(const ShieldedStores&) = delete;
	ShieldedStores(ShieldedStores&&) = delete;
	ShieldedStores& operator=(ShieldedStores&&) = delete;

private:
	template <class T>
	static void ignore(const T::Key& /*key*/, const Shared<typename T::Record>& /*before*/, void* /*context*/) {}
	template <class T>
	static bool wants_none(const T::Key& /*key*/, void* /*context*/) {
		return false;
	}
	/// @return The hook that notes nothing of @p T's writes, and says so where the store asks first.
	template <class T>
	[[nodiscard]] static T::Noted shield() {
		typename T::Noted hook{.note = &ignore<T>};
		if constexpr (requires { hook.wants; }) {
			hook.wants = &wants_none<T>;
		}
		return hook;
	}

	Song& model_;
	std::tuple<typename S::Noted...> outer_;
};

/// @brief For its life, the writes to stores @p S are noted by the innermost open frame that keeps their versions,
///        past the shields (ShieldedStores) and keep-nothing frames opened inside it: a write that records itself (a
///        structure write) inside an edit that shields those stores as its own to record. Where no keeping frame is
///        open over the model, the writes are noted as they would be without it.
template <capture_store... S>
class NotedPastShields {
public:
	explicit NotedPastShields(Song& model) : model_{model}, outer_{lift<S>(model)...} {}
	~NotedPastShields() {
		std::apply([&](const S::Noted&... outer) { ((void)S::on_noted(model_, outer), ...); }, outer_);
	}
	NotedPastShields(const NotedPastShields&) = delete;
	NotedPastShields& operator=(const NotedPastShields&) = delete;
	NotedPastShields(NotedPastShields&&) = delete;
	NotedPastShields& operator=(NotedPastShields&&) = delete;

private:
	/// @return The hook @p T had, the keeping frame's installed in its place where one is open over @p model.
	template <class T>
	[[nodiscard]] static T::Noted lift(Song& model) {
		const typename T::Noted current = T::on_noted(model, typename T::Noted{});
		(void)T::on_noted(model, kept_open<T>(model) ? capture_detail::kept_hook<T>().hook : current);
		return current;
	}

	Song& model_;
	std::tuple<typename S::Noted...> outer_;
};

/// @brief The param managers, shielded for an edit whose own records undo what it writes of them: an Edit's
///        consequences and lane records, which predate the managers' versions (store pairs come only from versioned
///        edits).
using ParamStoresShield = ShieldedStores<ClipParamRecords, BackedParamRecords>;

} // namespace deluge::project
