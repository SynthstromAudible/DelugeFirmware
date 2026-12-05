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

namespace deluge::playback {

/// @brief A recording pass: everything a take records between two boundaries (record start, play start, record off, a
///        launch's step end), one undo step absent other gestures. Passes count up: a later pass has a greater id.
enum class RecordingPass : uint32_t {};

/// @return The pass recording now.  [audio] [interaction]
[[nodiscard]] RecordingPass current_pass() noexcept;

/// @brief Ends the pass and begins the next: record start, play start, record off, a launch's step end.
///        [audio] [interaction]
void begin_pass() noexcept;

} // namespace deluge::playback
