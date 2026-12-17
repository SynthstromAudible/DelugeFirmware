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
/// @brief The names an `expressionData` element (or an older clip's flat attributes) gives the MPE dimensions.

#include "plugin/types/param.h"
#include "plugin/types/param_naming.h"

#include <array>
#include <span>

namespace deluge::project {

/// @brief The expression dimensions' names by id (0 pitch bend, 1 Y, 2 pressure), the names this firmware writes
/// first; `channelPressure` is the older name of pressure, read only.
inline constexpr auto kExpressionElementNames = std::to_array<plugin::ParamElementName>({
    {.group = {}, .name = "pitchBend", .id = plugin::ParamId{0}},
    {.group = {}, .name = "yExpression", .id = plugin::ParamId{1}},
    {.group = {}, .name = "pressure", .id = plugin::ParamId{2}},
    {.group = {}, .name = "channelPressure", .id = plugin::ParamId{2}},
});

/// @brief The expression names a file is written with: one per dimension.
inline constexpr std::span<const plugin::ParamElementName> kExpressionWrittenNames =
    std::span{kExpressionElementNames}.first(3);

} // namespace deluge::project
