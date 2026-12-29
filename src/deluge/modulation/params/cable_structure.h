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

import std;
import deluge.instruments.classic.patch;

namespace deluge::modulation {
class CompiledRouting;

/// @brief A sound's cables as a snapshot holds them: the compiled routing and the records in its order.
struct CableStructure {
	const CompiledRouting* routing{}; ///< null when there is none (no compile yet, or no memory for one)
	std::span<const instruments::classic::patch::CableRecord> records{};
};

} // namespace deluge::modulation
