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

namespace deluge::project {

/// @brief A track's id: its output's id while the output list is the runtime's.
enum class TrackId : uint32_t {};

/// @brief A kit row's id: its drum's id while the drum list is the runtime's.
enum class KitRowId : uint32_t {};

/// @brief A clip's id.
enum class ClipId : uint32_t {};

/// @brief An arrangement instance's id, minted by the model.
enum class InstanceId : uint32_t {};

/// @brief A clip row's id, minted by the model when the row is bound and kept while it lives; not saved.
enum class NoteRowId : uint32_t {};

} // namespace deluge::project
