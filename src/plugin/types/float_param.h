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

#include "plugin/types/mod_space.h"
#include "plugin/types/param.h"
#include "plugin/types/param_mapping.h"

import std.compat;

/// @file
/// @brief A param a plugin publishes: its id, name, range, default, flags and where modulation adds.
namespace deluge::plugin {

/// @brief One published param; values are in [min, max] in the param's own units.
struct FloatParam {
	ParamId id;                ///< Stable across versions (CLAP's clap_id).
	std::string_view name;     ///< Shown to users and written to files.
	float min = 0.f;           ///< The lowest value.
	float max = 1.f;           ///< The highest value.
	float default_value = 0.f; ///< A new instance's value.
	// The initializer lets a row leave the flags out
	ParamFlags flags{};                // NOLINT(readability-redundant-member-init)
	ModSpace space = ModSpace::Linear; ///< Where modulation adds.
	ModScope scope = ModScope::Part;   ///< Per part or per layer.
	/// An ENUM param's step names, step k at the value min + k (shown and typed by them); empty: a number.
	std::span<const std::string_view> choices{}; // NOLINT(readability-redundant-member-init): a row leaves it out
};

} // namespace deluge::plugin
