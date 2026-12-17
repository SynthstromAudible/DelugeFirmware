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

#include "instruments/classic/route_key.h"

#include "instruments/classic/cables.h"
#include "instruments/classic/params.h"
#include "plugin/types/param.h"

#include <array>
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>

namespace deluge::instruments::classic {

namespace {

/// The name a route key gives the unknown destination.
constexpr std::string_view kUnknownName = "none";

/// @brief Whether a route may end at @p param: a patched param or the unknown destination.
constexpr bool is_route_destination(plugin::ParamId param) {
	return param == kUnknownDestination || is_patched(param);
}

/// @brief The name a route key gives @p param, or empty where no route ends at it.
std::string_view destination_name(plugin::ParamId param) {
	if (param == kUnknownDestination) {
		return kUnknownName;
	}
	const plugin::ParamInfo* row = plugin::find_param(kParams, param);
	return is_patched(param) && row != nullptr ? row->file_name : std::string_view{};
}

} // namespace

std::string route_key(plugin::ParamId depth) {
	std::array<PatchSource, 3> sources{};
	std::size_t count = 0;
	plugin::ParamId at = depth;
	while (const std::optional<CableRoute> route = cable_route(at)) {
		sources[count++] = route->source;
		at = route->destination;
	}
	const std::string_view destination = destination_name(at);
	if (count == 0 || count > 2 || destination.empty()) {
		return {};
	}
	// The route unwinds from the outermost source in; a key names the source nearest the param first.
	std::string key{destination};
	for (std::size_t i = count; i-- > 0;) {
		key += '.';
		key += to_string(sources[i]);
	}
	return key;
}

std::optional<plugin::ParamId> route_of_key(std::string_view key) {
	const std::size_t first_dot = key.find('.');
	if (first_dot == std::string_view::npos) {
		return std::nullopt;
	}
	const std::string_view destination = key.substr(0, first_dot);
	std::optional<plugin::ParamId> id;
	if (destination == kUnknownName) {
		id = kUnknownDestination;
	}
	else if (const plugin::ParamInfo* row = plugin::find_param(kParams, destination)) {
		id = row->id;
	}
	if (!id || !is_route_destination(*id)) {
		return std::nullopt;
	}
	std::string_view rest = key.substr(first_dot + 1);
	for (int level = 0; level < 2; ++level) {
		const std::size_t dot = rest.find('.');
		const std::string_view name = rest.substr(0, dot);
		const PatchSource source = parse_patch_source(name);
		if (source == PatchSource::None) {
			return std::nullopt;
		}
		id = cable_depth_id(source, *id);
		if (!id || dot == std::string_view::npos) {
			return id;
		}
		rest = rest.substr(dot + 1);
	}
	return std::nullopt; // a third source
}

} // namespace deluge::instruments::classic
