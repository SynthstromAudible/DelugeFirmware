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

#include "serialization/parse_json.h"
#include "serialization/parse_xml.h"

#include <optional>
#include <string_view>
#include <utility>

import deluge.serialization.value;

/// @file
/// @brief The tree of a document in either text format, for specs and drivers that read both: parse_json() says where
/// a text stops being JSON and parse_xml() does not, so this keeps only whether there is a tree.
namespace deluge::test {

/// @brief The tree @p text parses to as JSON when @p is_json, else as XML.
/// @param text The document's text.
/// @param is_json Whether it is JSON.
/// @return The tree, or nothing where the text does not parse.
[[nodiscard]] inline std::optional<serialization::Value> tree_of(std::string_view text, bool is_json) {
	if (!is_json) {
		return serialization::parse_xml(text);
	}
	auto parsed = serialization::parse_json(text);
	return parsed ? std::optional<serialization::Value>{std::move(*parsed)} : std::nullopt;
}

} // namespace deluge::test
