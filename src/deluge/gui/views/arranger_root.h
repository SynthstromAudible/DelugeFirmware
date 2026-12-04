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
/// @brief What the code outside the arranger asks of it, whichever view hosts it: legacy's `ArrangerView` or the
///        arranger scene's root view. Each answer is legacy's own where legacy's view is the one asked.

#include <cstdint>
#include <optional>

class UI;

/// @brief Whether @p ui is the arranger.
[[nodiscard]] bool arrangerIs(UI* ui);
/// @brief Whether @p ui is the arranger showing the song's screen, no instance held: the tempo and the root note are
///        drawn on it rather than popped up.
[[nodiscard]] bool arrangerShowsSongScreen(UI* ui);
/// @brief Whether the arranger holds an instance's pad: legacy's view in its instance-hold mode, or the scene's hold.
[[nodiscard]] bool arrangerHoldingInstance();
/// @brief Where the held instance's pad sits, in ticks: the tempo shown and edited while an instance is held is the
///        tempo there. None with no instance held.
[[nodiscard]] std::optional<int32_t> arrangerPressedPos();
/// @brief Whether the screen follows the play cursor, judged again at @p pos (-1: the arrangement's live position).
void arrangerReassessFollow(int32_t pos = -1);
/// @brief Where a held instance's playback starts: the last main pad pressed's column start, -1 before any.
[[nodiscard]] int32_t arrangerLastInteractedArrangementPos();
