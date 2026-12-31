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

#include "model/project_bridge/lane_target.h"

#include "model/clip/clip.h"
#include "model/edits/param_address_for.h"
#include "model/lane_change.h"
#include "model/model_stack.h"
#include "model/song/song.h"
#include "modulation/params/param_collection.h"
#include "playback/playback_handler.h"
#include "project/baselines.h"
#include "project/param_address.h"
#include "project/param_layers.h"

import std.compat;

namespace deluge::bridge {

namespace {
/// Relaxed: a count for tests, read on the interaction tier while the render may build one too.
std::atomic<uint32_t> g_targetStackBuilds{0};

/// The lane's song, timeline and row: enough for where it plays, without its params.
::ModelStackWithNoteRow* row_stack_of(const LaneTarget& target, void* memory) {
	::ModelStackWithTimelineCounter* stack =
	    setupModelStackWithSong(memory, target.song)->addTimelineCounter(target.timeline);
	return target.kit_slot ? stack->addKitSlot(target.note_row_id)
	                       : stack->addNoteRow(target.note_row_id, target.note_row);
}
} // namespace

uint32_t targetStackBuilds() {
	return g_targetStackBuilds.load(std::memory_order_relaxed);
}

::ModelStackWithThreeMainThings* owner_stack_of(const LaneTarget& target, void* memory) {
	g_targetStackBuilds.fetch_add(1, std::memory_order_relaxed);
	return row_stack_of(target, memory)->addOtherTwoThings(target.owner, target.engine_manager);
}

::ModelStackWithAutoParam* stack_of(const LaneTarget& target, void* memory) {
	return owner_stack_of(target, memory)
	    ->addParam(target.collection, target.summary, target.param_id, target.auto_param);
}

LaneTarget target_of(const ::ModelStackWithAutoParam& stack, std::optional<project::ParamAddress> address) {
	return LaneTarget{
	    .address = address,
	    .song = stack.song,
	    .timeline = stack.getTimelineCounterAllowNull(),
	    .note_row_id = stack.noteRowId,
	    .note_row = stack.getNoteRowAllowNull(),
	    .kit_slot = stack.isKitSlot(),
	    .owner = stack.owner,
	    .engine_manager = stack.paramManager,
	    .collection = stack.paramCollection,
	    .summary = stack.summary,
	    .kind = stack.kind,
	    .param_id = stack.paramId,
	    .auto_param = stack.autoParam,
	};
}

// doc_of is defined in modulation/automation/auto_param.cpp, beside ModelStackWithAutoParam::doc() and the unheld lane.

std::optional<project::ParamAddress> address_of(const LaneTarget& lane) {
	return lane.address ? lane.address : edits::addressFor(lane);
}

LaneTiming lane_timing(const LaneTarget& lane) {
	LaneTiming timing{};
	if (lane.timeline == nullptr) {
		return timing;
	}
	// A row with its own length and play position answers for itself: the stack carries the row, not its params.
	alignas(::ModelStackWithNoteRow) char memory[MODEL_STACK_MAX_SIZE];
	const ::ModelStackWithNoteRow& stack = *row_stack_of(lane, memory);
	timing.loop_length = stack.getLoopLength();
	if (lane.timeline != static_cast<::TimelineCounter*>(lane.song)) {
		timing.recording_linearly = static_cast<::Clip*>(lane.timeline)->getCurrentlyRecordingLinearly();
	}
	timing.backtracking_could_loop_back = lane.timeline->backtrackingCouldLoopBackToEnd();
	if (playbackHandler.isEitherClockActive()) {
		timing.live_pos = stack.getLivePos();
		timing.cut_pos = stack.getPosAtWhichPlaybackWillCut();
		timing.reversed = stack.isCurrentlyPlayingReversed();
	}
	return timing;
}

void notify_modified(const ::ModelStackWithAutoParam& stack, const model::LaneChange& change) {
	stack.paramCollection->notifyParamModifiedInSomeWay(target_of(stack, std::nullopt), change);
}

project::LaneFrame frame_of(const LaneTarget& target) {
	if (target.collection != nullptr) {
		return target.collection->frameOf(target.param_id);
	}
	if (target.address && target.song != nullptr) {
		return {.baseline = project::baseline_for(target.song->project, *target.address)};
	}
	return {};
}

} // namespace deluge::bridge
