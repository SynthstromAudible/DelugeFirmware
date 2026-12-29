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

#include "instruments/classic/cables.h"
#include "plugin/types/param.h"

import std.compat;
import deluge.serialization.value;

// Transitional, removed by B: the cables' hand codec on Value, for the legacy load and save of main's files.

namespace deluge::instruments::classic {

/// @brief The most cables one param manager holds.
inline constexpr size_t kMaxCables = 32;

/// @brief One cable as a file holds it: its route, its polarity, and its depth's automation leaf, which the host reads.
struct CableState {
	PatchSource source{PatchSource::None};
	/// A param, another cable's depth, or kUnknownDestination.
	plugin::ParamId destination{};
	Polarity polarity{Polarity::Bipolar};
	/// The cable's `amount`: the host's automation leaf, pointing into the decoded tree.
	const serialization::Value* amount{nullptr};

	/// @brief The id of this cable's depth.
	/// @return The depth id, or a default-constructed id when the destination already carries three sources or is
	///         not a valid destination (neither a cable depth nor a param id below 256).
	[[nodiscard]] plugin::ParamId depth() const;
};

/// @brief Whether an automation leaf holds something (a non-zero value, or automation): the host's reading of it.
using AmountTest = std::function<bool(const serialization::Value& amount)>;

/// @brief The cables a `patchCables` node holds, as the runtime keeps them: each cable's depth-controlling cables
/// first, then the cable; at most kMaxCables.
///
/// Drops what the runtime drops: a cable with no known source, no destination or an empty amount, `x` → `pitch`
/// (a 3.2.0-alpha mistake), a cable repeating an earlier cable's source and destination, and a depth-controlling
/// cable repeating a source among its siblings. An AFTERTOUCH cable defaults to unipolar. #5425's `amountLayered`
/// is an amount that makes its cable whatever it holds (@p contains_something is not asked); a cable #5425 marks
/// `absent="1"` makes none, while the cables controlling its depth are kept on its route's depth.
/// @param patch_cables       The file's `patchCables` node.
/// @param contains_something The host's test of whether an `amount` leaf holds something.
/// @return The kept cables, depth controllers before the cable they control.
[[nodiscard]] std::vector<CableState> decode_cables(const serialization::Value& patch_cables,
                                                    const AmountTest& contains_something);

/// @brief The cables a `patchCables` node holds, and whether it held more than a param manager can.
struct DecodedCables {
	std::vector<CableState> cables; ///< As decode_cables keeps them.
	bool over_limit{false};         ///< A cable, or a cable controlling a kept one's depth, was left out: no room.
};

/// @brief decode_cables, saying too whether the node held a cable past the kMaxCables it keeps, or a cable controlling
/// a kept cable's depth that found no room: a load drops it and says so (too many patch cables).
/// @param patch_cables       The file's `patchCables` node.
/// @param contains_something The host's test of whether an `amount` leaf holds something.
[[nodiscard]] DecodedCables decode_cable_set(const serialization::Value& patch_cables,
                                             const AmountTest& contains_something);

/// @brief A cable's depth lane as a file holds it: the depth's id, and its `amount` leaf.
struct CableDepthLeaf {
	plugin::ParamId depth;
	const serialization::Value* amount{nullptr};
};

/// @brief The depth lanes of @p cables: each cable's whose depth has an id. A cable whose depth has none (its
/// destination already carries three sources, or is no destination) keeps its route but has no lane, so no lane is
/// stored under another param's id.
/// @param cables The cables, as decode_cables keeps them.
/// @return Their lanes' ids and leaves, in the cables' order.
[[nodiscard]] std::vector<CableDepthLeaf> depth_leaves(std::span<const CableState> cables);

/// @brief One cable as a file writes it: a cable to a param, and the cables controlling its depth, each with the index
/// of its record, whose depth lane the host renders as the cable's `amount`.
struct EncodedCable {
	CableRoute route;
	Polarity polarity{Polarity::Bipolar};
	size_t record{};
	/// The route has no cable of its own (#5425's `absent="1"`): only the cables controlling its depth are written,
	/// and `record` names its first controller.
	bool absent{false};
	struct Controller {
		PatchSource source{PatchSource::None};
		Polarity polarity{Polarity::Bipolar};
		size_t record{};
	};
	std::vector<Controller> depth_controllers;
};

/// @brief The cables a `patchCables` node holds, in the records' order: each cable to a param, followed by the cables
/// whose destination is its depth, in the records' order. A depth cable whose cable is absent (#5425's `absent="1"`)
/// is written beneath its route, marked absent, where the first of its route's controllers is.
/// @param records The clip's cables in the order the save walks them (their `amount` is not read).
[[nodiscard]] std::vector<EncodedCable> encode_cables(std::span<const CableState> records);

/// @brief The `patchCables` array a layered sound element holds for a set's cables: one boxed `patchCable` item per
/// route as encode_cables nests them, each naming its source and destination (`none` for one no param has) and holding
/// its polarity and `amount`, or `absent` for a route with no cable of its own, and the items of the cables controlling
/// its depth under `depthControlledBy`. The three spans run in step, one entry per cable.
/// @param depths     Each cable's depth id.
/// @param polarities Each cable's polarity, a Polarity's value.
/// @param amounts    Each cable's depth lane as the file writes it.
/// @return The array, empty for no cables.
[[nodiscard]] serialization::Value encode_cable_list(std::span<const plugin::ParamId> depths,
                                                     std::span<const uint8_t> polarities,
                                                     std::span<const serialization::Value> amounts);

} // namespace deluge::instruments::classic
