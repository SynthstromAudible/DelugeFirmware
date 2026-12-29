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

#include "project/document.h"

#include <expected>
#include <functional>
#include <string>
#include <string_view>

import deluge.serialization.value;

namespace deluge::project {

/// @brief Faults a spec injects into the round trip, to prove the gate catches them.
struct EqualityFaults {
	std::function<void(serialization::Value&)> on_encoded; ///< applied to the encoded document before it is written
	std::function<void(SongDocument&)> on_decoded;         ///< applied to the second decode
};

/// @brief The members a layered save holds a song's param state in, each keyed by where it is: the song's `paramLayers`
/// and `songParams`, each output's and drum's `defaultParams` and baseline tags, each clip's own set, CCs and
/// `expressionData`, and each kit row's. A melodic row's expression is left out: the document does not hold it.
/// @param root A song document's root.
/// @return A map from each member's place (`instruments[0].sound.defaultParams`) to the member.
[[nodiscard]] serialization::Value param_members(const serialization::Value& root);

/// @brief The model-equality check for one song: parse @p songText, decode the model's parts (A), encode them, write
/// JSON, parse it and decode again (B); require A == B, each as a save keeps it (its cables in the order a save writes
/// them, an expression set that holds nothing as none), and that B encodes to the same JSON as A. A song saved with
/// param layers must also be written with the param members it holds (param_members).
/// @param songText The song document.
/// @param isJson   True when @p songText is JSON, false when it is XML.
/// @param faults   Faults to inject into the round trip; none by default.
/// @return Nothing, or what differed, naming the first record that did.
[[nodiscard]] std::expected<void, std::string> check_equality(std::string_view songText, bool isJson,
                                                              const EqualityFaults& faults = {});

/// @brief Whether two saves of a song hold the same song: parse each (@p aIsJson, @p bIsJson say how), decode the
/// model's parts and require them equal.
/// @param a      The first song document.
/// @param aIsJson True when @p a is JSON, false when it is XML.
/// @param b      The second song document.
/// @param bIsJson True when @p b is JSON, false when it is XML.
/// @return Nothing, or what differed, naming the first record that did.
[[nodiscard]] std::expected<void, std::string> compare_songs(std::string_view a, bool aIsJson, std::string_view b,
                                                             bool bIsJson);

/// @brief Whether two documents hold the same tree (keys, order, scalar text); whitespace and layout are ignored.
/// @param a      The first document.
/// @param aIsJson True when @p a is JSON, false when it is XML.
/// @param b      The second document.
/// @param bIsJson True when @p b is JSON, false when it is XML.
/// @return Nothing, or the path of the first entry that differs.
[[nodiscard]] std::expected<void, std::string> compare_trees(std::string_view a, bool aIsJson, std::string_view b,
                                                             bool bIsJson);

} // namespace deluge::project
