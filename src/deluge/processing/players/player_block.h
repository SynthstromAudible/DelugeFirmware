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
class Clip;
class NoteRow;
class ParamManagerForTimeline;

namespace deluge::players {

/// @brief [render] The players' work at the start of each block, with the record events: each sound-family instance
/// whose player does not play the sets it renders from is bound by its
///        switch routine (a switch the routine was not called at: counted), each player follows its sets, and (host
///        builds) each is compared with its manager.
void playBlock(::Song& song);

/// @brief Where @p clip (nullptr: none) stands, or @p row in it when the row plays on its own: where a bind derives.
[[nodiscard]] Position positionOf(Clip* clip, NoteRow* row);

/// @brief Bind @p player to @p manager (nullptr or empty: unbind), a clip's or row's sets when @p of_clip, else a
///        clipless set, deriving every value at @p at.
void bindTo(SoundPlayer& player, ParamManagerForTimeline* manager, bool of_clip, const Position& at);
/// @copydoc bindTo(SoundPlayer&, ParamManagerForTimeline*, bool, const Position&)
void bindTo(TrackPlayer& player, ParamManagerForTimeline* manager, bool of_clip, const Position& at);

#if ALPHA_OR_BETA_VERSION
/// Blocks the shadow compared.
extern uint32_t playerShadowBlocks;
/// Lanes, summed over the blocks, whose player played another value than its manager, a switch aside.
extern uint32_t playerShadowMismatches;
/// Lanes, summed over the blocks, that differ because a switch derived the player (a seek) where the manager grabbed,
/// until the lane next reaches a node.
extern uint32_t playerShadowSwitched;
/// The first mismatch.
extern ShadowMismatch playerShadowFirst;
/// Binds playBlock made because no switch routine had: each a switch path that does not call bindPlayer.
extern uint32_t playerLateBinds;
/// Render reads that fell back to a manager for want of a player playing it.
extern uint32_t playerManagerReads;
/// Value changes a player dispatched to its owner (the Sound's reactions, the view flag).
extern uint32_t playerReactions;
/// Param LPF reactions the Sound made (notifyValueChangeViaLPF), whoever asked.
extern uint32_t soundLpfReactions;
/// The audio take loop's rebinds, and the played values they changed (each a value the next take lost).
extern uint32_t playerTakeLoops;
extern uint32_t playerTakeLoopChanges;
#endif

} // namespace deluge::players
