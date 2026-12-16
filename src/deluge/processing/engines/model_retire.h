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

// The engine's retire of model payloads, apart from the rest of the engine: the model's memory hooks reach it without
// the engine's headers.

#include "project/model_memory.h"

#include <cstddef>

namespace AudioEngine {

/// @brief [interaction] Free the model payload @p link heads once two render blocks have begun since, holding it by
///        its own link (no allocation, whatever the burst). At once if the render has never run.
void retireModel(deluge::project::RetireLink* link) noexcept;
/// @return The most model payloads that have waited at once since boot.
std::size_t modelRetiredMostPending() noexcept;

} // namespace AudioEngine
