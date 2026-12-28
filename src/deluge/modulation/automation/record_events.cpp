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

#include "modulation/automation/record_events.h"

#include "definitions.h"
#include "libdeluge/system.h"
#include "model/channel/instance_copy.h"
#include "model/channel/recording_changes.h"
#include "model/channel/take_repeats.h"
#include "model/model_log.h"
#include "model/model_stack.h"
#include "model/project_bridge/lane_target.h"
#include "model/snapshot/param_snapshot.h"
#include "model/song/song.h"
#include "modulation/automation/auto_param.h"
#include "modulation/automation/lane_command.h"
#include "modulation/automation/working_copies.h"
#include "modulation/params/staged_repeat.h"
#include "playback/playback_handler.h"
#include "project/lane_write_scope.h"
#include "project/param_address.h"
#include "project/param_automation.h"
#include "project/param_edit.h"
#include "project/param_layers.h"
#include "project/param_node.h"
#include "project/version_capture.h"
import std.compat;
import deluge.base.concurrency.spsc_ring;

using namespace deluge::log::literals;
using deluge::model::model_log;

namespace deluge::modulation {

#if ALPHA_OR_BETA_VERSION
uint32_t recordWritesWithoutAddress = 0;
uint32_t unheldLaneWrites = 0;
uint32_t laneSplits = 0;
uint32_t recordRingFullFallbacks = 0;
uint32_t renderUndoCalls = 0;
uint32_t renderUndoCloses = 0;
uint32_t renderNodeGrowths = 0;
#endif

namespace {
/// Room for the values one interaction-tier pass records between two render blocks.
constexpr std::size_t kRecordEventCapacity = 64;
base::concurrency::SpscRing<RecordEvent, kRecordEventCapacity> g_recordEvents;

/// [task] The Edits' changes queued, freed by the commit after the render made them.
std::vector<std::unique_ptr<LaneCommand>> g_commands;

/// Make @p command's change to @p lane, a working copy.
void applyCommand(project::DocAutoParam& lane, const LaneCommand& command, project::LaneFrame frame) {
	switch (command.kind) {
	case LaneCommand::Kind::BASE:
		project::set_base(lane, frame.baseline, command.value);
		break;
	case LaneCommand::Kind::REGION: {
		const snapshot::RegionContext& r = command.region;
		if (r.hold) {
			(void)project::hold_value_for_region(frame, lane, static_cast<uint32_t>(command.pos),
			                                     static_cast<uint32_t>(command.length), r.effectiveLength,
			                                     r.interpolation.ramp_in, r.interpolation.ramp_out, r.recordingLinearly,
			                                     r.clockActive, r.livePos, r.currentlyPlayingReversed);
			break;
		}
		(void)project::setValueForRegion(frame, lane, static_cast<uint32_t>(command.pos),
		                                 static_cast<uint32_t>(command.length), command.value, r.effectiveLength,
		                                 r.interpolation.ramp_in, r.interpolation.ramp_out, r.recordingLinearly,
		                                 r.clockActive, r.livePos, r.currentlyPlayingReversed);
		break;
	}
	case LaneCommand::Kind::CLEAR:
		lane.clear_nodes();
		break;
	case LaneCommand::Kind::PASTE:
		project::pasteRegion(frame, lane, command.pos, command.endPos, command.scale, command.loopLength,
		                     command.isPatchCable, command.pasted);
		break;
	}
}
} // namespace

void reserveForRecordedWrite(project::ParamNodeVector& nodes) {
	const auto room = static_cast<size_t>(kNodesPerRecordedWrite) * (g_recordEvents.size() + 1);
	if (nodes.capacity() < nodes.size() + room) {
		// Grown by at least its size, so a run of writes copies the nodes a logarithmic number of times.
		if (!nodes.reserveExtra(static_cast<int32_t>(std::max(room, nodes.size())))) {
			model_log::debug("no room reserved for a recorded write: the render grows the lane"_f);
		}
	}
}

bool postRecordEvent(const RecordEvent& event) {
	return g_recordEvents.try_push(event);
}

void postLaneCommand(const bridge::LaneTarget& lane, LaneCommand command, size_t room) {
	const WorkingCopy found = find_working_copy(*lane.collection, lane.param_id);
	project::DocAutoParam* copy = found.copy;
	if (copy == nullptr) {
		return;
	}
	g_commands.push_back(std::make_unique<LaneCommand>(std::move(command)));
	RecordEvent event{.song = lane.song,
	                  .copy = found.handle,
	                  .baseline = bridge::frame_of(lane).baseline,
	                  .command = g_commands.back().get()};
	const std::optional<project::ParamAddress> address = bridge::address_of(lane);
	AudioExcludedSection section;
	reserveForRecordedWrite(copy->write_nodes());
	if (copy->nodes().capacity() < copy->nodes().size() + room) {
		(void)copy->write_nodes().reserveExtra(static_cast<int32_t>(room));
	}
	if (!address || !postRecordEvent(event)) {
		// The render is excluded: make what it has queued, then this, so the changes land in order
		applyRecordEvents(*lane.song);
		applyCommand(*copy, *event.command, {.baseline = event.baseline});
		noteWorkingCopyWritten(*copy);
	}
}

// [audio], or [task] with the render excluded: then the interaction tier is the only consumer while it runs.
void applyRecordEvents(::Song& song) {
	// The take's values landing: its own records are its undo, so no step takes them
	const deluge::project::VersionCapture frame{song.project, deluge::project::VersionCapture::Keeps::Nothing};
	const deluge::project::LaneWriteScope lane_scope{deluge::project::LaneWrite::RecordingCommit};
	for (std::size_t n = 0; n < kRecordEventCapacity; n++) {
		const std::optional<RecordEvent> popped = g_recordEvents.try_pop();
		if (!popped) {
			break;
		}
		const RecordEvent& event = *popped;
		if (event.song != &song) {
			continue;
		}
		project::DocAutoParam* lane = copy_at(event.copy);
		if (lane == nullptr) {
			continue; // the take was released before the render reached the value
		}
#if ALPHA_OR_BETA_VERSION
		const size_t capacity = lane->nodes().capacity();
#endif
		if (event.command != nullptr) {
			applyCommand(*lane, *event.command, {.baseline = event.baseline});
		}
		else {
			AutoParam::writeRecordedValue(*lane, event);
		}
		noteWorkingCopyWritten(*lane);
#if ALPHA_OR_BETA_VERSION
		if (lane->nodes().capacity() != capacity) {
			++renderNodeGrowths;
		}
#endif
	}
}

void applyRecordQueue() {
	const project::LaneWriteScope scope{project::LaneWrite::RecordingCommit};
	if (currentSong != nullptr) {
		const project::VersionCapture frame{currentSong->project, project::VersionCapture::Keeps::Nothing};
		AudioExcludedSection section;
		applyRecordEvents(*currentSong);
	}
	g_commands.clear(); // every queued Edit's change has been made
}

void commitRecording(::Song& song) {
	const project::VersionCapture frame{song.project, project::VersionCapture::Keeps::Nothing}; // the take is its undo
	const project::LaneWriteScope scope{project::LaneWrite::RecordingCommit};
	// A take's arrangement instances: what the render made since the last commit, into the store
	channel::commit_instance_copies(song);
	// An arrangement take's repeats first: each of its lanes, or its working copy, holds every repeat counted
	catchUpArrangementTakes(song);
	if (g_recordEvents.empty() && workingCopiesHeld() == 0) {
		return;
	}
	{
		AudioExcludedSection section;
		applyRecordEvents(song);
	}
	g_commands.clear(); // every queued Edit's change has been made
	if (playbackHandler.recording != RecordingMode::OFF) {
		commitWorkingCopies();
	}
	else {
		releaseWorkingCopies(); // the take is over: its lanes play from the model's published snapshots
	}
}

void commitBeforeJob(::Song& song) {
	const project::VersionCapture frame{song.project, project::VersionCapture::Keeps::Nothing}; // the take is its undo
	const project::LaneWriteScope scope{project::LaneWrite::RecordingCommit};
	// What the render reported, first: an arrangement take's end closes its instance before its copy ends below
	channel::record_take(song);
	// A take's instances: copies armed while recording, ended once it stops (the commit below releases them)
	channel::arm_or_end_instance_copies(song);
	const bool recording = playbackHandler.recording != RecordingMode::OFF;
	static bool takeOpen = false;
	// The latch may drift back on a lane a knob was turning when recording began, or when its take ended. Only here:
	// an edit that ends a take and commits along the way makes no copy before it is whole.
	const bool takeEnded = takeEndedSinceLastAsked();
	// A copy made now holds every repeat of its take the render counted
	catchUpArrangementTakes(song);
	if (recording && (!takeOpen || takeEnded)) {
		copyOverriddenLanes(song);
	}
	takeOpen = recording;
	channel::remove_dropped_clips(song); // no gesture holds a clip or a place here
	commit_take(song);
	// Each arrangement take's next repeat, ahead of the render, from its source as the take now stands
	channel::top_up_take_repeats(song);
}

void commit_take(::Song& song) {
	commitRecording(song);
	channel::record_take(song);
}

void forgetRecordEvents(const ::Song& song) {
	AudioExcludedSection section;
	if (currentSong != nullptr && currentSong != &song) {
		applyRecordEvents(*currentSong);
	}
	while (g_recordEvents.try_pop()) {}
}

} // namespace deluge::modulation
