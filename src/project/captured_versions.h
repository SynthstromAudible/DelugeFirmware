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
/// @brief The records a step replaced, store by store: each record's version before the step and after it.

#include "project/capture_stores.h"
#include "project/containers.h"
#include "project/shared.h"

import std.compat;

namespace deluge::project {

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

} // namespace capture_detail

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

/// @return Whether @p a and @p b are one record's same version: by S::same() where the store says what more than the
///         value its other records judge by (a lane's node-state id), else by value.
template <class S>
[[nodiscard]] bool same_record(const typename S::Record& a, const typename S::Record& b) {
	if constexpr (requires { S::same(a, b); }) {
		return S::same(a, b);
	}
	else {
		return a == b;
	}
}

/// @brief Calls @p visit with a default-made store tag for each store of @p List, in order: `visit(S{})`.
template <class... S, class Visit>
void for_each_store(StoreList<S...> /*list*/, const Visit& visit) {
	(visit(S{}), ...);
}

} // namespace deluge::project
