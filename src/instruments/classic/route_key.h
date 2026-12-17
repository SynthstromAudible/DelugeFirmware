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
/// @brief How a song file names a cable route in its baseline tables (#5425's `presetPatchCables` and
/// `presetPatchCablePolarities` keys): the route's destination param, then its sources from the param outward, joined
/// by `.` (`lpfFrequency.envelope2`, `lpfFrequency.envelope2.aftertouch`). A cable to a destination the instrument
/// does not know is `none.<source>`.

#include "plugin/types/param.h"

#include <optional>
#include <string>
#include <string_view>

namespace deluge::instruments::classic {

/// @brief The key of the route whose depth is @p depth.
/// @param depth A cable depth id: one or two sources onto a patched param or the unknown destination.
/// @return The key, or empty for an id that is no such route.
[[nodiscard]] std::string route_key(plugin::ParamId depth);

/// @brief The depth of the route @p key names: route_key's inverse.
/// @param key A route's key.
/// @return The depth id, or nullopt for a key naming no route (an unknown param or source, a param no cable reaches,
/// no source or more than two).
[[nodiscard]] std::optional<plugin::ParamId> route_of_key(std::string_view key);

} // namespace deluge::instruments::classic
