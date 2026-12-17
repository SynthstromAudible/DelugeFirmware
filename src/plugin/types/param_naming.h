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

#include "plugin/types/param.h"
#include "plugin/types/plugin_id.h"
#include "plugin/types/remote_controls.h"
#include "plugin/types/set_layout.h"

#include <algorithm>
#include <optional>
#include <span>
#include <string_view>

namespace deluge::plugin {

/// @brief A param as a file names it where it points at one (a knob's target): the param's file name and, for a
/// cable's depth, the source of the cable nearest the param and the source of the cable controlling that depth.
/// An empty view is absent.
struct ParamRef {
	std::string_view param;
	std::string_view source;
	std::string_view second_source;
	[[nodiscard]] constexpr bool operator==(const ParamRef&) const = default;
};

/// @brief The name a param element gives one param: a flat attribute (`group` empty), or an attribute of a group
/// element (`envelope1`'s `attack`, `delay`'s `rate`). A param element's names are not its knobs' (ParamRef): a
/// sound's `volume` is its post-FX volume, which a knob names `volumePostFX`. Both views are of string literals, so a
/// reader may pass `name.data()` where a C string is wanted.
struct ParamElementName {
	std::string_view group;
	std::string_view name;
	ParamId id;
	[[nodiscard]] constexpr bool operator==(const ParamElementName&) const = default;
};

/// @brief The row of @p names a param element's @p name has, inside @p group (empty: a flat attribute).
/// @param names The element's names.
/// @param group The group element the name is in, or empty.
/// @param name  The attribute's name.
/// @return The row, or nullptr when the element names no param so.
[[nodiscard]] constexpr const ParamElementName* find_element_name(std::span<const ParamElementName> names,
                                                                  std::string_view group, std::string_view name) {
	for (const ParamElementName& row : names) {
		if (row.group == group && row.name == name) {
			return &row;
		}
	}
	return nullptr;
}

/// @brief Whether @p group is a group element @p names has (`envelope1`, `delay`, `equalizer`).
/// @param names The element's names.
/// @param group A key of the element.
/// @return True when some row is in @p group.
[[nodiscard]] constexpr bool is_element_group(std::span<const ParamElementName> names, std::string_view group) {
	return !group.empty()
	       && std::ranges::any_of(names, [&](const ParamElementName& row) { return row.group == group; });
}

/// @brief How a plugin names its params in files: its id, a file name → id map, the inverse, the rule a mod knob's
/// target follows (nullptr: none), the pages a new owner's mod knobs start on (none: they start on nothing), the
/// names a param element gives its params, the runs of ids they are stored in, and their rows. The views a ref holds
/// point into the plugin's static names.
struct ParamNaming {
	PluginId plugin;
	std::optional<ParamId> (*id_of)(const ParamRef& ref);
	ParamRef (*ref_of)(ParamId id);
	ParamId (*mod_knob_target)(ParamId id);
	std::span<const RemotePage> knob_pages;
	std::span<const ParamElementName> elements;
	std::span<const ParamBlock> blocks;
	std::span<const ParamInfo> params;
	/// A param element as a layered file holds it: its members in order, and which a save writes.
	std::span<const SetMember> layout;
};

/// @brief The naming of @p plugin in @p namings, or nullptr.
/// @param namings The available namings.
/// @param plugin The plugin to look up.
/// @return The matching naming, or nullptr.
[[nodiscard]] constexpr const ParamNaming* naming_for(std::span<const ParamNaming> namings, PluginId plugin) {
	for (const ParamNaming& naming : namings) {
		if (naming.plugin == plugin) {
			return &naming;
		}
	}
	return nullptr;
}

} // namespace deluge::plugin
