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
#include <optional>

class Song;
class Clip;
class NoteRow;
class ParamManagerForTimeline;
class ParamCollection;
class ModelStackWithNoteRow;
class ModelStackWithThreeMainThings;

namespace deluge::players {

/// @brief [render] The players' work at the start of each block, with the record events: each sound-family instance
/// whose player does not play the sets it renders from is bound by its
///        switch routine (a switch the routine was not called at: counted), each player follows its sets, and (host
///        builds) each is compared with its manager.
void playBlock(::Song& song);
/// [interaction] Room in each instrument's expression player for the most rows any of its clips has, so a launch on
/// the render binds every row it plays with no allocation. Walks the clips only after an announced change.
void reserveExpressionRoom(::Song& song);

/// @brief Where @p clip (nullptr: none) stands, or @p row in it when the row plays on its own: where a bind derives.
[[nodiscard]] Position positionOf(Clip* clip, NoteRow* row);

/// @brief Bind @p player to @p manager (nullptr or empty: unbind), a clip's or row's sets when @p of_clip, else a
///        clipless set, deriving every value at @p at.
void bindTo(SoundPlayer& player, ParamManagerForTimeline* manager, bool of_clip, const Position& at);
/// @copydoc bindTo(SoundPlayer&, ParamManagerForTimeline*, bool, const Position&)
void bindTo(TrackPlayer& player, ParamManagerForTimeline* manager, bool of_clip, const Position& at);

/// @brief The player playing @p manager's sets, or nullptr.
[[nodiscard]] Binding* playerOf(ParamManagerForTimeline& manager);
/// @brief [render] Step the sets @p manager holds at @p stack, as its processCurrentPos() did: a player playing them
///        advances them, the manager stepping its expression set alone; else the manager steps them all.
/// @return The ticks to the earlier next event, or nothing when neither has automation to step.
[[nodiscard]] std::optional<int32_t> stepParams(ParamManagerForTimeline& manager, ModelStackWithThreeMainThings& stack,
                                                int32_t ticksSinceLast, bool reversed, bool didPingpong,
                                                bool mayInterpolate);

/// @brief Whether @p manager has params to tick this block: its expression set's, where a player plays its other sets
///        (which the player ticks); else any of its sets'.
[[nodiscard]] bool paramsToTick(ParamManagerForTimeline& manager);
/// @brief [render] Tick @p manager's params by @p samples at @p stack (see paramsToTick).
void tickParams(ParamManagerForTimeline& manager, ModelStackWithThreeMainThings& stack, int32_t samples);

/// @brief The recording facts a lane stepped at @p stack takes (as AutoParam::processCurrentPos took them).
[[nodiscard]] project::lane_play::Recording recordingAt(const ModelStackWithNoteRow& stack);
/// @brief What a clip or row at @p stack hands its player: the arguments its manager took, and the recording facts.
[[nodiscard]] Advance advanceAt(const ModelStackWithNoteRow& stack, int32_t ticksSinceLast, bool reversed,
                                bool didPingpong, bool mayInterpolate);

/// @brief A manager stepped (or ticked) a lane of @p collection in playback: counted (host) when a player plays the
///        set, an expression set aside.
void noteManagerStep(ParamCollection& collection);
/// The probe (host): a manager stepped an automated lane or a tick moved one, whatever its set.
void noteManagerPlayback();
void noteManagerTick(ParamCollection& collection);

#if ALPHA_OR_BETA_VERSION
/// Binds a clip's or row's step made because no switch routine had bound its player.
extern uint32_t playerDemandBinds;
/// Binds playBlock made because no switch routine had: each a switch path that does not call bindPlayer.
extern uint32_t playerLateBinds;
/// Render reads that fell back to a manager for want of a player playing it.
extern uint32_t playerManagerReads;
/// Lanes a manager stepped, and ticked, on the render in a set a player plays (host builds): each should be the
/// player's alone.
extern uint32_t soundFamilyManagerSteps;
extern uint32_t soundFamilyManagerTicks;
/// Manager steps of an expression set a player plays (a melodic instrument's clip or row, a sound drum's row): host.
extern uint32_t expressionManagerSteps;
/// Every manager step and tick of a lane during playback, whatever its set (host): zero once no manager plays.
extern uint32_t managerRenderSteps;
/// Reactions an expression set's manager made to a change (each one its player should have made, once bound).
extern uint32_t expressionManagerReactions;
/// Value changes a player dispatched to its owner (the Sound's reactions, the view flag).
extern uint32_t playerReactions;
/// Param LPF reactions the Sound made (notifyValueChangeViaLPF), whoever asked.
extern uint32_t soundLpfReactions;
/// The audio take loop's rebinds, and the played values they changed (each a value the next take lost).
extern uint32_t playerTakeLoops;
extern uint32_t playerTakeLoopChanges;
#ifdef DELUGE_HOST
/// Blocks in which a player played other sets than its instance renders from, with no event announced (host net for
/// the walk playBlock no longer makes each block: RS-PLAYER-BINDINGS).
extern uint32_t playerStaleBindings;
#endif
#endif

} // namespace deluge::players
