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

#include <cstdint>

/// @file
/// @brief How a float param's modulation combines, and how many values of it there are at once.
namespace deluge::plugin {

/// @brief The space modulation adds in, for a param: what a cable's depth means on it.
enum class ModSpace : uint8_t {
	Linear, ///< Plain units.
	Log,    ///< Octaves of the value (min > 0): a frequency or a time.
	Level,  ///< The value's square root (min >= 0): a level, heard as a square law.
	Scale,  ///< A factor: each cable multiplies the value by 1 + depth·(s − 1), a bipolar s by 1 + depth·s; so two
	        ///< cables on a loudness never cancel.
};

/// @brief How many values of a param there are at once: one per voice part, or one for the layer.
enum class ModScope : uint8_t {
	Part,  ///< Each part has its own: it may read the note's sources.
	Layer, ///< One for the layer: it reads the layer's sources alone.
};

} // namespace deluge::plugin
