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
/// @brief One param lane resolved for one operation: what it is, whose it is, and where the engine keeps it.
///
/// A LaneTarget is resolved from a ParamAddress on the interaction tier (the bridge's lane functions in
/// param_stack.h), or taken from an engine stack (target_of) where a param change is notified on either tier. It is
/// used at once, so a clip, row or collection that moves later is never read through a stale one; the one holder past
/// its operation is a playhead move's deferred delay notify (playback::MoveEffects), held only until the move's
/// section ends. Its owner is typed, so code that needs the sound or the MIDI instrument behind a lane
/// reaches it without a cast from the engine stack's owner slot.

#include "model/lane_change.h"
#include "model/lane_owner.h"
#include "plugin/types/param_kind.h"
#include "project/param_address.h"
#include "project/param_layers.h"

import std.compat;

class AutoParam;
class ModelStackWithAutoParam;
class ModelStackWithThreeMainThings;
class NoteRow;
class ParamCollection;
class ParamCollectionSummary;
class ParamManager;
class Song;
class TimelineCounter;

namespace deluge::project {
class DocAutoParam;
} // namespace deluge::project

namespace deluge::bridge {

using model::LaneOwner;
using model::owner_of;

/// @brief One lane resolved for one operation. Never stored past it.
struct LaneTarget {
	/// The lane's address; absent for a lane with no owner in a song (a sound being set up, a preview).
	std::optional<project::ParamAddress> address;
	::Song* song{nullptr};
	/// The clip whose params these are, or the song for the song's own; null for an owner's backed-up params.
	::TimelineCounter* timeline{nullptr};
	int32_t note_row_id{0};
	/// The kit row or melodic row whose params these are; null otherwise.
	::NoteRow* note_row{nullptr};
	/// Whether note_row_id is a kit row's slot, the render playing it as published
	/// (ModelStackWithNoteRow::isKitSlot()).
	bool kit_slot{false};
	LaneOwner owner;
	/// The engine's param manager holding the lane's sets. Its remaining readers, each to go: a set's unplayed reaction
	/// (unplayed_reactions.cpp), lane publication (lane_publication.cpp), the delay type (delay_type.cpp),
	/// param_set.cpp, and owner_stack_of; the resolver fills it. Cable work reads none: it edits the model, and the
	/// player follows at the publish (bridge::sound_cables_at).
	::ParamManager* engine_manager{nullptr};
	::ParamCollection* collection{nullptr};
	::ParamCollectionSummary* summary{nullptr};
	/// The collection's param kind, as the stack carries it.
	plugin::ParamKind kind{};
	/// The param's runtime index in @ref collection.
	int32_t param_id{0};
	::AutoParam* auto_param{nullptr};
};

/// @brief [host] How many engine stacks have been built from a LaneTarget (owner_stack_of, which stack_of builds
/// through): a test reads it before and after a call to see that the call built none.
[[nodiscard]] uint32_t targetStackBuilds();

/// @brief The engine stack of @p target's owner (no collection or param), built in @p memory.
/// @param target The lane.
/// @param memory MODEL_STACK_MAX_SIZE bytes, aligned as ModelStackWithAutoParam, which the stack lives in.
/// @return The stack.
[[nodiscard]] ::ModelStackWithThreeMainThings* owner_stack_of(const LaneTarget& target, void* memory);

/// @brief The engine stack @p target stands for, built in @p memory, for engine code that takes one.
/// @param target The lane.
/// @param memory MODEL_STACK_MAX_SIZE bytes, aligned as ModelStackWithAutoParam, which the stack lives in.
/// @return The stack.
[[nodiscard]] ::ModelStackWithAutoParam* stack_of(const LaneTarget& target, void* memory);

/// @brief The target @p stack names, its owner the stack's own.
/// @param stack   The engine stack.
/// @param address The lane's address, if it has one.
/// @return The target.
[[nodiscard]] LaneTarget target_of(const ::ModelStackWithAutoParam& stack,
                                   std::optional<project::ParamAddress> address);

/// @brief The store @p target's lane reads, by the engine stack's tier rule: where its collection keeps it on the
///        render tier or inside a playhead move, the model's own on the interaction tier (which may move the owner's
///        lanes into the tree).
///        Builds no stack and reads no manager: ModelStackWithAutoParam::doc() forwards here.
/// @param target The lane.
/// @return The store, or null for a lane nothing holds.
[[nodiscard]] project::DocAutoParam* doc_of(const LaneTarget& target);

/// @brief [interaction] The frame @p target's lane is held in: its collection's owner's baseline for it, else (no
///        collection) the baseline its address names in its song, else baseline 0.
[[nodiscard]] project::LaneFrame frame_of(const LaneTarget& target);

/// @brief [render] or [interaction] Tells @p stack's collection its param changed, through the lane @p stack stands
///        for (target_of): the one place an engine stack becomes a notify's lane.
/// @param stack  The changed param.
/// @param change The change as its writer knows it.
void notify_modified(const ::ModelStackWithAutoParam& stack, const model::LaneChange& change);

/// @brief What a write to a lane reads from its clip's and note row's playback, at the moment it is asked.
struct LaneTiming {
	int32_t loop_length{0};                   ///< the clip's, or the note row's own when it loops on its own
	bool recording_linearly{false};           ///< the clip records linearly (a song's own lanes never do)
	bool backtracking_could_loop_back{false}; ///< the timeline's
	// With the clock active only:
	int32_t live_pos{0};
	int32_t cut_pos{0}; ///< where playback will cut
	bool reversed{false};
};

/// @brief [interaction] @p lane's address: its own when it carries one, else the one its song, timeline, row, owner,
/// kind and param id name (edits::addressFor(lane), with its alpha checks). Builds no stack and reads no manager.
[[nodiscard]] std::optional<project::ParamAddress> address_of(const LaneTarget& lane);

/// @brief [interaction] The playback facts of @p lane's clip and note row; a lane with no timeline has none.
/// @param lane The lane.
/// @return The facts: the clock's (live pos, cut pos, reversed) only while it is active.
[[nodiscard]] LaneTiming lane_timing(const LaneTarget& lane);

/// A lane is plain data: the move section's queue copies it, and holds it zero-initialised.
static_assert(std::is_trivially_copyable_v<LaneTarget>);

} // namespace deluge::bridge
