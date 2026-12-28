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

import std.compat;

/// @file
/// @brief What a plugin leases from its host: a resource's kind, which says what a view of it points at, and a lease.
namespace deluge::plugin {

/// @brief What a resource is, and so what a view of it points at.
enum class ResourceKind : uint8_t {
	FloatWavetable,   ///< A flat-read table (Kind::PLAIN); a view is a `const dsp::fp::wavetable::View*`.
	FloatWavetable2D, ///< A rotating table (Kind::ROTATING); a view is a `const dsp::fp::wavetable::View*`.
};
/// @brief A lease on one resource.
using ResourceHandle = uint32_t;
inline constexpr ResourceHandle kNoResource = 0; ///< No lease: its view is null.

} // namespace deluge::plugin
