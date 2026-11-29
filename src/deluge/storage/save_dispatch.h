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
#include <string>

namespace deluge::storage {

/// @brief Everything a dispatched save needs, captured at dispatch time.
///
/// @note This is the snapshot. Once dispatched, the op reads ONLY these fields for anything crossing
///       its yield points -- never live Browser or UI state, which the UI task can mutate while the
///       op is yielded. The snapshot rule covers LIFETIME, not CURRENCY: a completion that MUTATES
///       state needs a currency check as well as a liveness one.
struct SaveRequest {
	bool mayOverwrite{};
	/// @brief `collectingSamples` at dispatch: live state, so it is not read again once the save is running.
	bool collectingSamples{};
	std::string filePath;    ///< getCurrentFilePath() at dispatch.
	std::string enteredText; ///< enteredText at dispatch.
	std::string dirPath;     ///< currentDir at dispatch.
};

} // namespace deluge::storage
