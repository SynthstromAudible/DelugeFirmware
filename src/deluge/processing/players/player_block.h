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

#include "definitions.h"
#include "processing/players/binding.h"
#include "processing/players/param_reads.h"
#include "processing/players/played_set.h"
#include "processing/players/sound_player.h"
#include "project/owner_key.h"
#include "project/topology/ids.h"
import std.compat;

class Song;
class Clip;
class InstrumentClip;
class NoteRow;
class ParamManagerForTimeline;
class ParamCollection;
class ModelStackWithNoteRow;
class ModelStackWithThreeMainThings;
class Output;

namespace deluge::players {

class ActiveClipSets;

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
/// @return Where the row at @p slot of @p clip's row players stands (ClipPlayer::slot_play()): its own position where
///         it has one, else the clip's (and for no row there).
[[nodiscard]] Position positionOf(InstrumentClip& clip, int32_t slot);

/// @brief Bind @p player to @p manager (nullptr or empty: unbind), a clip's or row's sets when @p of_clip, else a
///        clipless set, deriving every value at @p at; @p owner is the sets' owner as the view knows it (none: an
///        owner with no address, the sample preview).
void bindTo(SoundPlayer& player, ParamManagerForTimeline* manager, bool of_clip, const Position& at,
            const std::optional<project::OwnerKey>& owner);
/// @copydoc bindTo(SoundPlayer&, ParamManagerForTimeline*, bool, const Position&, const
/// std::optional<project::OwnerKey>&)
void bindTo(TrackPlayer& player, ParamManagerForTimeline* manager, bool of_clip, const Position& at,
            const std::optional<project::OwnerKey>& owner);

/// @brief The owner key of @p output's own sets: its active clip's (an audio clip owns its own), else its clipless
///        set's; none for an output with no id.
[[nodiscard]] std::optional<project::OwnerKey> ownerKeyOf(const Output& output);

/// @brief What a clip's or row's sets play from now: its instance's player (a sound's or a track's; none for MIDI and
///        CV) and its instrument's clip player (expression, arp, CCs), each null where it plays another owner.
struct OwnerPlayers {
	Binding* instance{};
	ActiveClipSets* clip{};
	const NoteRow* row{}; ///< the row whose sets the clip player plays (null: the clip's own, or row_id's)
	/// A melodic row played from its published record, its sets found by its id (none: row's)
	std::optional<project::NoteRowId> row_id{};
	/// @brief [render] Whether either has an automated lane to step.
	[[nodiscard]] bool has_automation() const;
	/// @brief [render] Play turned round on the owner: each set's interpolations turn and it steps at the next advance.
	void pingponged() const;
	/// @brief [render] Step the owner's sets: the instance's player, then the clip player's sets of the owner.
	/// @return The ticks to the earliest next event, if any is automated.
	[[nodiscard]] std::optional<int32_t> advance(const Advance& advance) const;
};

/// @brief [render] Whether the song's own params hold automation a tick must step.
[[nodiscard]] bool songParamsAutomated(::Song& song);
/// @brief [render] Step the song's own params @p ticksSinceLast ticks forward (the arranger's tick, or the session's
///        while it records the arrangement).
/// @return Ticks until the song's params next change, if they do.
[[nodiscard]] std::optional<int32_t> stepSongParams(::Song& song, int32_t ticksSinceLast);
[[nodiscard]] Advance advanceAt(const ModelStackWithNoteRow& stack, int32_t ticksSinceLast, bool reversed,
                                bool didPingpong, bool mayInterpolate);

#if ALPHA_OR_BETA_VERSION
/// Binds a clip's or row's step made because no switch routine had bound its player.
extern uint32_t playerDemandBinds;
/// Binds playBlock made because no switch routine had: each a switch path that does not call bindPlayer.
extern uint32_t playerLateBinds;
/// Render reads that fell back to a manager for want of a player playing it: the sum, and each site's.
extern uint32_t playerManagerReads;
extern std::array<uint32_t, std::to_underlying(ManagerReadSite::Count)> playerManagerReadsBy;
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
/// Row sets a clip player's bind found no room for (each left on its manager until room is made): the interaction
/// tier makes room before a row can be bound, so none.
extern uint32_t playerRoomMisses;
/// Blocks' bound players whose owner, as the view knows it, is not their owner's now (an owner that got or changed its
/// id after the bind: Song::adoptOutput, adoptDrum): adoption precedes every bind, so none.
extern uint32_t playerOwnerMismatches;
#endif
#endif

} // namespace deluge::players
