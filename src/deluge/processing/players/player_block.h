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

#include "definitions_cxx.hpp"
#include "processing/players/sound_player.h"
#include <cstdint>

class Song;

namespace deluge::players {

/// @brief [render] The players' work at the start of each block, with the record events: the commands posted to them
///        are applied, each sound-family instance's player is bound to the sets its instance renders from (taking
///        their managers' cursors) or follows them, and, in shadow, each player is compared with its manager.
void playBlock(::Song& song);

#if ALPHA_OR_BETA_VERSION
/// Blocks the shadow compared.
extern uint32_t playerShadowBlocks;
/// Lanes, summed over the blocks, whose player played another value than its manager.
extern uint32_t playerShadowMismatches;
/// The first of them.
extern ShadowMismatch playerShadowFirst;
#endif

} // namespace deluge::players
