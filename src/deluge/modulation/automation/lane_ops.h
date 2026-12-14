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
/// @brief AutoParam's operations as free functions over a lane (a bridge::LaneTarget) and explicit positions and loop
/// lengths: no ModelStack. AutoParam's stack-taking members forward here for the collections' fan-out and the render's
/// binding until those callers go (P5-4a2c3c).

#include "modulation/action/action_type.h"
#include "project/interpolation.h"
#include "project/lane_view.h"
#include "project/param_edit.h"

#include <cstdint>

class Action;
class CopiedParamAutomation;
class AutoParamState;
struct StolenParamNodes;

namespace deluge::bridge {
struct LaneTarget;
}

namespace deluge::automation {

/// @brief @p lane's loop length: its row's own where the row loops on its own, else its timeline's; 0 for a lane
/// with no timeline (a clipless lane, a set being set up).
[[nodiscard]] int32_t loop_length_of(const bridge::LaneTarget& lane);
/// @brief What @p lane plays from: the collection's played lane on the render, the model's lane otherwise.
[[nodiscard]] project::LaneView lane_view_of(const bridge::LaneTarget& lane);

/// @brief Set @p lane's value to @p value with no undo record and no automation written (an expression bumped back
/// to 0, a preset's own value). On the render, the value plays and the interaction tier is asked to make it the base.
void set_current_value_no_reversion(const bridge::LaneTarget& lane, int32_t value);
/// @brief A value the user set on @p lane: recorded as automation while recording, an override while playing over
/// nodes, else the new base; logged for undo when @p shouldLogAction.
/// @param livePos -1 to read the playhead.
void set_current_value_from_user(const bridge::LaneTarget& lane, int32_t value, bool shouldLogAction = true,
                                 int32_t livePos = -1, bool mayDeleteNodesInLinearRun = true, bool doMPEMode = false);
/// @brief Tell the player and the interface of a scalar written to @p lane's store already (a snapshot's patch).
void project_scalar_from_store(const bridge::LaneTarget& lane, int32_t oldValue, bool isPlaying);
/// @brief Tell the player and the interface of a region written to @p lane's store already, by the branch the
/// region kernel took (@p result).
void project_region_from_store(const bridge::LaneTarget& lane, int32_t oldValue, bool automatedBefore,
                               project::RegionWriteResult result);
/// @brief Set @p value over [@p pos, @p pos + @p length) of @p lane (a held pad), joined to the lane around it as
/// @p interpolation says, logged in an Action of @p actionType.
void set_value_for_region(const bridge::LaneTarget& lane, uint32_t pos, uint32_t length, int32_t value,
                          project::Interpolation interpolation, ActionType actionType = ActionType::NOTE_EDIT);
/// @brief set_value_for_region() with @p interpolation for a region (@p length non-zero on a lane with a timeline),
/// else set_current_value_from_user().
void set_value_possibly_for_region(const bridge::LaneTarget& lane, int32_t value, int32_t pos, int32_t length,
                                   project::Interpolation interpolation, bool mayDeleteNodesInLinearRun = true);
/// @brief Make [@p startPos, @p startPos + @p length) of @p lane one value; returns the region's first node's index,
/// or -1 on a region the kernel rejects.
int32_t homogenize_region(const bridge::LaneTarget& lane, int32_t startPos, int32_t length, int32_t startValue,
                          bool interpolateLeftNode, bool interpolateRightNode, int32_t effectiveLength, bool reversed,
                          int32_t posAtWhichClipWillCut = 2147483647);
/// @brief Delete @p lane's automation, recorded in @p action (optional), notifying unless @p shouldNotify is false. An
/// automated lane keeps the value it showed (players::shownValue()) as its base, so its player and its unplayed readers
/// agree on it.
void delete_automation(const bridge::LaneTarget& lane, Action* action, bool shouldNotify = true);
/// @brief As delete_automation(), the nodes erased through the recording kernel: the record of the clear, its clip
///        value after it (the value shown, where the lane does not reveal its clip value) with it.
/// @param value_after The lane's value after the clear, where the clear sets one (an expression set's clear leaves
///                    each dimension at 0); none for the rule above.
/// @return The record; none where the lane held no nodes and kept its clip value.
[[nodiscard]] std::optional<project::LaneRecord>
delete_automation_recorded(const bridge::LaneTarget& lane, bool shouldNotify = true,
                           std::optional<int32_t> value_after = std::nullopt);
/// @brief Delete @p lane's nodes in [@p pos, @p pos + @p length) of a @p loop_length loop (an MPE note deleted).
void delete_nodes_within_region(const bridge::LaneTarget& lane, int32_t pos, int32_t length, int32_t loop_length);
/// @brief While recording, an overridden lane drifts back: its working copy is made.
void override_from_now(const bridge::LaneTarget& lane);
/// @brief Whether @p lane interpolates in float (the tempo).
[[nodiscard]] bool use_float_interpolation(const bridge::LaneTarget& lane);
/// @brief @p lane's value at @p pos of a @p loop_length loop, from the left or (@p reversed) the right of a step.
[[nodiscard]] int32_t value_at_pos(const bridge::LaneTarget& lane, uint32_t pos, int32_t loop_length,
                                   bool reversed = false);
/// @brief Take @p lane's value at @p pos (a playhead move); @p before is what played.
void grab_value_from_pos(const bridge::LaneTarget& lane, uint32_t pos, int32_t loop_length, int32_t before);
/// @brief Seek @p lane to @p pos of a @p loop_length loop: the player playing it plays from there.
void set_play_pos(const bridge::LaneTarget& lane, uint32_t pos, int32_t loop_length, bool reversed);
/// @brief Drop @p lane's nodes at or after @p newLength, recorded in @p action (optional).
void trim_to_length(const bridge::LaneTarget& lane, uint32_t newLength, Action* action, int32_t loop_length);
/// @brief Swap @p state (an undo record's value, base and nodes) with @p lane's own, and notify.
void swap_state(const bridge::LaneTarget& lane, AutoParamState* state);
/// @brief Copy @p lane's nodes in [@p startPos, @p endPos) into @p copiedParamAutomation.
void copy(const bridge::LaneTarget& lane, int32_t startPos, int32_t endPos,
          CopiedParamAutomation* copiedParamAutomation, bool isPatchCable, int32_t loop_length);
/// @brief Paste @p copiedParamAutomation over [@p startPos, @p endPos) of @p lane, scaled by @p scaleFactor.
void paste(const bridge::LaneTarget& lane, int32_t startPos, int32_t endPos, float scaleFactor,
           CopiedParamAutomation* copiedParamAutomation, bool isPatchCable, int32_t loop_length);
/// @brief Delete [@p startPos, @p startPos + @p lengthToDelete) from @p lane's timeline (shift + <> in the arranger).
void delete_time(const bridge::LaneTarget& lane, int32_t startPos, int32_t lengthToDelete, int32_t loop_length);
/// @brief Move @p lane's nodes in [@p pos, @p pos + @p length) by @p offset (1 or -1), recorded in @p action.
void move_region_horizontally(const bridge::LaneTarget& lane, int32_t pos, int32_t length, int32_t offset,
                              int32_t lengthBeforeLoop, Action* action);
/// @brief Move @p lane's non-interpolating node at @p pos by @p offset, recorded in @p action.
void nudge_non_interpolating_nodes_at_pos(const bridge::LaneTarget& lane, int32_t pos, int32_t offset,
                                          int32_t lengthBeforeLoop, Action* action);
/// @brief Take @p lane's nodes in [@p pos, @p pos + @p regionLength) of a @p loopLength loop into
/// @p stolenNodeRecord (when given), deleting them.
void steal_nodes(const bridge::LaneTarget& lane, int32_t pos, int32_t regionLength, int32_t loopLength, Action* action,
                 StolenParamNodes* stolenNodeRecord = nullptr);
/// @brief Put @p stolenNodeRecord's nodes into @p lane at @p pos, over what is there.
void insert_stolen_nodes(const bridge::LaneTarget& lane, int32_t pos, int32_t regionLength, int32_t loopLength,
                         Action* action, StolenParamNodes* stolenNodeRecord);
/// @brief Freeze the device (ALPHA/BETA) on a region deluge::project::homogenizeRegion() rejects, before it is asked.
void freeze_on_rejected_region(const project::DocAutoParam& p, int32_t startPos, int32_t length, bool reversed,
                               int32_t posAtWhichClipWillCut);
/// @brief The distance from @p pos to @p lane's next node (a node right at @p pos disregarded).
[[nodiscard]] int32_t distance_to_next_node(const bridge::LaneTarget& lane, int32_t pos, int32_t loop_length,
                                            bool reversed);

} // namespace deluge::automation
