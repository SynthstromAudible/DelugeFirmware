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
#include "modulation/automation/lane_ops.h"

#include "modulation/automation/auto_param.h"
#include "modulation/params/param_behaviour.h"
#include "project/automation_codec.h"

#include "definitions_cxx.hpp"
#include "dsp/core/fixed_point.h"
#include "gui/l10n/l10n.h"
#include "gui/views/view.h"
#include "hid/buttons.h"
#include "io/debug/log.h"
#include "libdeluge/system.h"
#include "memory/general_memory_allocator.h"
#include "memory/heaps.h"
#include "model/action/action.h"
#include "model/action/action_logger.h"
#include "model/clip/instrument_clip.h"
#include "model/drum/drum.h"
#include "model/edits/param_address_for.h"
#include "model/model_stack.h"
#include "model/note/note_row.h"
#include "model/project_bridge/lane_target.h"
#include "model/settings/runtime_feature_settings.h"
#include "model/song/song.h"
#include "modulation/automation/copied_param_automation.h"
#include "modulation/automation/record_events.h"
#include "modulation/automation/working_copies.h"
#include "modulation/params/lane_publication.h"
#include "modulation/params/param_collection.h"
#include "modulation/params/param_manager.h"
#include "modulation/params/param_node.h"
#include "modulation/params/param_set.h"
#include "playback/mode/playback_mode.h"
#include "playback/move_section.h"
#include "playback/playback_handler.h"
#include "playback/playhead_checks.h"
#include "playback/recording_pass.h"
#include "processing/engines/audio_engine.h"
#include "processing/players/binding.h"
#include "processing/players/player_block.h"
#include "processing/players/player_commands.h"
#include "processing/players/playing_value.h"
#include "project/edit_guard.h"
#include "project/lane_play.h"
#include "project/param_automation.h"
#include "project/param_edit.h" // the DOM kernels the engine edit ops forward to
#include "storage/storage_manager.h"
#include "util/exceptions.h"
#include "util/functions.h"
#include "util/notify.h"
#include "util/structural_edit_probe.h"
#include <algorithm>
#include <cstdint>
#include <math.h>
#include <string>
#include <utility>

namespace deluge::automation {

namespace {
/// What @p lane shows now: the player's value where one plays it, else the model's. By its collection, as a lane in
/// hand is (no address lookup), so the render may ask it.
int32_t shown(const bridge::LaneTarget& lane) {
	return lane.collection != nullptr ? players::shownValue(*lane.collection, lane.param_id) : 0;
}

bool is_automated(const project::DocAutoParam& doc) {
	return !doc.nodes().empty();
}

bool is_automated(project::LaneView lane) {
	return !lane.empty();
}

/// @brief @p lane as a lane operation tells its collection of a change: without its address, as the engine members
/// these operations replace did. The change then tells the view nothing (`commonEffects` tells it only of a lane named
/// by its address); an operation's caller tells it where it should.
bridge::LaneTarget as_notified(const bridge::LaneTarget& lane) {
	bridge::LaneTarget notified = lane;
	notified.address.reset();
	return notified;
}
} // namespace

// The regions deluge::project::homogenizeRegion() rejects. It bails on them in all builds; alpha/beta also freezes.
void freeze_on_rejected_region([[maybe_unused]] const deluge::project::DocAutoParam& p,
                               [[maybe_unused]] int32_t startPos, [[maybe_unused]] int32_t length,
                               [[maybe_unused]] bool reversed, [[maybe_unused]] int32_t posAtWhichClipWillCut) {
#if ALPHA_OR_BETA_VERSION
	// Chasing "E433" / "GGGG" error (probably now largely solved - except got E435).
	if (length <= 0) {
		FREEZE_WITH_ERROR("E427");
	}
	else if (startPos < 0) {
		FREEZE_WITH_ERROR("E437");
	}
	else if (!p.nodes().empty() && p.nodes()[0].pos < 0) {
		FREEZE_WITH_ERROR("E436");
	}
	else if (!reversed && posAtWhichClipWillCut <= startPos) {
		FREEZE_WITH_ERROR("E428"); // Chasing Leo's GGGG error (probably now solved).
	}
	else if (reversed && startPos < posAtWhichClipWillCut) {
		// Sean: potentially solved by PR https://github.com/SynthstromAudible/DelugeFirmware/pull/4445
		FREEZE_WITH_ERROR("E445");
	}
	else if (reversed && startPos == posAtWhichClipWillCut) {
		FREEZE_WITH_ERROR("HHHH");
	}
#endif
}

int32_t loop_length_of(const bridge::LaneTarget& lane) {
	if (lane.note_row != nullptr && lane.note_row->loopLengthIfIndependent() != 0) {
		return lane.note_row->loopLengthIfIndependent();
	}
	return lane.timeline != nullptr ? lane.timeline->getLoopLength() : 0;
}

project::LaneView lane_view_of(const bridge::LaneTarget& lane) {
	if (memory::onRenderTier()) {
		return lane.collection->playedLane(lane.param_id);
	}
	const project::LaneFrame frame = deluge::bridge::frame_of(lane);
	return project::LaneView::of(*bridge::doc_of(lane), frame.baseline, frame.range);
}

// This is mostly for "expression" params, which we frequently want to bump back to 0 - often when there is no
// automation, or when playback is stopped.
void set_current_value_no_reversion(const bridge::LaneTarget& lane, int32_t value) {
	const int32_t oldValue = shown(lane); // what plays: the player's, where one plays it
	if (deluge::memory::onRenderTier()) {
		// The render writes no model lane: it plays the value now. A lane being recorded takes it as the base of the
		// render's working copy; any other asks the interaction tier to make it the base. The base the render sees is
		// the published one, or, for a lane with no nodes, what it plays.
		const project::LaneView played = lane_view_of(lane);
		if (deluge::project::DocAutoParam* copy = deluge::modulation::workingCopy(*lane.collection, lane.param_id)) {
			deluge::project::set_base(*copy, deluge::bridge::frame_of(lane).baseline, value);
			deluge::modulation::noteWorkingCopyWritten(*copy);
		}
		else {
			deluge::modulation::requestLaneBase(*lane.collection, lane.param_id,
			                                    played.empty() ? oldValue : played.base, value);
		}
		const bool automatedNow = is_automated(played);
		lane.collection->notifyParamModifiedInSomeWay(
		    as_notified(lane),
		    {.before = oldValue, .after = value, .automated_before = automatedNow, .automated_now = automatedNow});
		return;
	}
	project::set_base(*bridge::doc_of(lane), deluge::bridge::frame_of(lane).baseline, value);
	deluge::modulation::postLaneCommand(lane, {.kind = deluge::modulation::LaneCommand::Kind::BASE, .value = value}, 0);
	bool automatedNow = is_automated(*bridge::doc_of(lane));
	lane.collection->notifyParamModifiedInSomeWay(
	    as_notified(lane),
	    {.before = oldValue, .after = value, .automated_before = automatedNow, .automated_now = automatedNow});
}

// Clip not required, but if you don't supply it, you can't record anything.
// livePos may be supplied as -1, meaning get it live. Or, you can override this by specifying one.
// The main purpose of mayDeleteNodesInLinearRun is so that it can be prevented from happening for MPE recording - even
// though MPE will normally interpolate for internal synths, we want to preserve the original MIDI as closely as
// possible in case they later switch it from Synth to MIDI output.
void set_current_value_from_user(const bridge::LaneTarget& lane, int32_t value, bool shouldLogAction, int32_t livePos,
                                 bool mayDeleteNodesInLinearRun, bool doMPEMode) {
	if (lane.song != nullptr) {
		deluge::modulation::commitRecording(*lane.song); // what this reads includes what was recorded
	}
	deluge::project::DocAutoParam& doc = *bridge::doc_of(lane);
	auto& nodesRef = doc.nodes();
	const int32_t oldValue = shown(lane); // what plays: the player's, where one plays it
	bool automatedBefore = is_automated(doc);
	bool automationChanged = false;
	bool recorded = false;      // the write went to the render as a recorded value
	uint32_t overrideSince = 0; // the override time the playing-over-nodes override takes, when it does

	bool isPlaying = (playbackHandler.isEitherClockActive() && !playbackHandler.ticksLeftInCountIn
	                  && (lane.timeline == nullptr || lane.timeline->isPlayingAutomationNow()));

	if (isPlaying) {

		// If recording...
		if (playbackHandler.recording != RecordingMode::OFF && lane.timeline != nullptr
		    && lane.timeline->armedForRecording) {

			// If in record mode and shift button held down, delete automation
			if (Buttons::isShiftButtonPressed()) {

				if (is_automated(doc)) {
					Action* action =
					    actionLogger.getNewAction(ActionType::AUTOMATION_DELETE, ActionAddition::NOT_ALLOWED);
					delete_automation(lane, action);
					deluge::base::notify::notice(deluge::l10n::String::STRING_FOR_PARAMETER_AUTOMATION_DELETED);
				}
				return;
			}

			Action* action = actionLogger.step_for(ActionType::RECORD, deluge::playback::current_pass());

			const deluge::bridge::LaneTiming timing = bridge::lane_timing(lane);
			if (livePos == -1) {
				livePos = timing.live_pos;
			}

			// We're going to clear 0.2s of time ahead of the current play pos. Why?
			// 1. While recording, any nodes in that region are going to be ignored anyway.
			// 2. If recording is exited, we want to have a 0.2s transition before going back to the next node
			uint32_t timePerInternalTick = playbackHandler.getTimePerInternalTick();
			int32_t ticksToClear =
			    (uint16_t)deluge::project::lane_play::kSamplesToClearAfterRecord / timePerInternalTick;

			// If the Clip is too short to meaningfully record anything / not cause an error
			int32_t effectiveLength = timing.loop_length;
			if (ticksToClear >= effectiveLength) {
				delete_automation(lane, nullptr);
				goto getOut;
			}

			// Ok, now we know we're gonna change stuff, so back up our state
			if (action) {
				action->recordParamChangeIfNotAlreadySnapshotted(lane, false);
			}

			// What the kernel reads beyond the lane's nodes, read here; what it decides from the nodes, the render
			// decides when it writes the event, so a second write before its next block sees the first.
			deluge::modulation::RecordEvent event{
			    .song = lane.song,
			    .baseline = bridge::frame_of(lane).baseline,
			    .livePos = livePos,
			    .value = value,
			    .ticksToClear = ticksToClear,
			    .effectiveLength = effectiveLength,
			    .posAtWhichPlaybackWillCut = timing.cut_pos,
			    .timePerInternalTick = timePerInternalTick,
			    .reversed = timing.reversed,
			    .recordingLinearly = timing.recording_linearly,
			    .mpe = doMPEMode,
			};
			// We'll just not bother with the linear-run delete if reversed, for now... or ever...
			event.deleteLinearRun = mayDeleteNodesInLinearRun && !event.reversed
			                        && deluge::modulation::params::may_interpolate(lane.kind, lane.param_id);
			// Wait, I can no longer see why this matters...
			event.backtrackingCouldLoopBack = timing.backtracking_could_loop_back;
			const std::optional<deluge::project::ParamAddress> address = bridge::address_of(lane);
			// The render records into a copy of the lane it owns; the model hears at the next commit. Without a copy
			// the value is set, not recorded.
			const deluge::modulation::WorkingCopy made = deluge::modulation::makeWorkingCopy(
			    lane, deluge::modulation::kNodesPerRecordedWrite,
			    doMPEMode ? deluge::modulation::Hold::WRITES : deluge::modulation::Hold::TAKE);
			deluge::project::DocAutoParam* copy = made.copy;
			if (copy != nullptr) {
				AudioExcludedSection section;
				deluge::modulation::reserveForRecordedWrite(copy->write_nodes());
				event.copy = made.handle;
				if (!address || !deluge::modulation::postRecordEvent(event)) {
					// The render is excluded: write what it has queued, then this, so the writes land in order.
					deluge::modulation::applyRecordEvents(*lane.song);
					AutoParam::writeRecordedValue(*copy, event);
					deluge::modulation::noteWorkingCopyWritten(*copy);
#if ALPHA_OR_BETA_VERSION
					++(address ? deluge::modulation::recordRingFullFallbacks
					           : deluge::modulation::recordWritesWithoutAddress);
#endif
				}
				// Played now, latched until the next node (MPE: for now), before the render can move it on. The clip
				// value under the take's nodes stays (#5425's setLiveValue).
				deluge::players::postPlayed(*lane.collection, lane.param_id,
				                            doMPEMode ? deluge::players::PlayerCommand::Kind::TEMPORARY
				                                      : deluge::players::PlayerCommand::Kind::LATCH,
				                            value);
				automationChanged = true;
				recorded = true;
			}
		}

		// Or if not recording...
		else {
			if (!nodesRef.empty()) {
				override_from_now(lane);
				overrideSince = deluge::project::lane_play::override_stamp(AudioEngine::audioSampleTimer);
			}
		}
	}

	// Needed for recorded input. Every UI-gesture producer of this log is a deluge::edits::SetParamValue Edit whose
	// idempotent pre-log records the consequence; this call then dedupes to a no-op for them
	// (Action::containsConsequenceParamChange). The one remaining live producer is drum-MPE recorded input
	// (drum.cpp's recording guard is commented out, so note_row.cpp's recordPolyphonicExpressionEvent live-play
	// branch reaches here when stopped).
	//
	// If still unautomated (or not currently playing), record value change. A recorded value automates the lane.
	if ((!recorded && nodesRef.empty()) || !isPlaying) {
		if (value != oldValue) { // against what plays, as the Edit's pre-log compares
			actionLogger.recordUnautomatedParamChange(lane);
		}
	}

getOut:
	// The edit is the lane's new base, which save reads, and what it plays now; a recorded value is played already.
	// Resolved again: the automation delete commits the take, which may have moved the lane's store.
	if (!recorded) {
		project::set_base(*bridge::doc_of(lane), deluge::bridge::frame_of(lane).baseline, value);
		deluge::modulation::postLaneCommand(lane, {.kind = deluge::modulation::LaneCommand::Kind::BASE, .value = value},
		                                    0);
		// Played at the next block, as the render heard a manager's write; the snapshot brings the base at its
		// publish. Over the lane's nodes while playing, the value plays until the override ends, which no snapshot
		// holds
		// A new override taken here carries its time; otherwise the player keeps whatever override or latch it holds
		// (a TEMPORARY leaves it)
		const bool overrides = isPlaying && !bridge::doc_of(lane)->nodes().empty() && overrideSince != 0;
		deluge::players::postPlayed(*lane.collection, lane.param_id,
		                            overrides ? deluge::players::PlayerCommand::Kind::OVERRIDE
		                                      : deluge::players::PlayerCommand::Kind::TEMPORARY,
		                            value, overrides ? overrideSince : 0);
	}
	bool automatedNow = recorded || is_automated(*bridge::doc_of(lane));
	lane.collection->notifyParamModifiedInSomeWay(lane, {.before = oldValue,
	                                                     .after = value,
	                                                     .automation_changed = automationChanged,
	                                                     .automated_before = automatedBefore,
	                                                     .automated_now = automatedNow});
}

void project_scalar_from_store(const bridge::LaneTarget& lane, int32_t oldValue, bool isPlaying) {
	// The store's base was already written model-first (ParamSnapshot::applyPatch); this tells the
	// player and the interface, reproducing setCurrentValueInResponseToUserInput's non-recording scalar tail. A
	// scalar patch never touches nodes, so isAutomated is invariant across the write (automatedBefore ==
	// automatedNow) and the notify's automationChanged is false, matching the getOut: tail.
	auto& nodesRef = bridge::doc_of(lane)->nodes();
	// The playing-non-recording latch (the else-branch of the recording check): held until we hit some nodes.
	if (isPlaying && !nodesRef.empty()) {
		override_from_now(lane);
	}
	const int32_t written =
	    project::base_value(deluge::bridge::frame_of(lane).baseline, *bridge::doc_of(lane)); // the patch's base
	const bool overrides = isPlaying && !nodesRef.empty();
	deluge::players::postPlayed(
	    *lane.collection, lane.param_id,
	    overrides ? deluge::players::PlayerCommand::Kind::OVERRIDE : deluge::players::PlayerCommand::Kind::TEMPORARY,
	    written, overrides ? deluge::project::lane_play::override_stamp(AudioEngine::audioSampleTimer) : 0);
	bool automatedNow = is_automated(*bridge::doc_of(lane));
	lane.collection->notifyParamModifiedInSomeWay(
	    lane, {.before = oldValue, .after = written, .automated_before = automatedNow, .automated_now = automatedNow});
}

void project_region_from_store(const bridge::LaneTarget& lane, int32_t oldValue, bool automatedBefore,
                               project::RegionWriteResult result) {
	// The store (nodes + base) was already written model-first (ParamSnapshot::applyPatch's region
	// kernel). Reproduce setValueForRegion's post-mutation tail from the branch
	// the kernel took (result.currentValueEffect): the value-taking branches play result.played, the
	// value written (the clip value only where the write covered the whole loop); NotifyOnly plays on.
	using deluge::project::RegionCurrentValueEffect;
	if (result.currentValueEffect == RegionCurrentValueEffect::NotifyOnly) {
		// clock-active, playhead outside: the base did not change and the player plays the lane's automation on; only
		// the interface hears of it (the value it played once pushed the unchanged base to the player)
		if (lane.address) {
			view.notifyParamAutomationOccurred(deluge::project::OwnerKey::of(*lane.address));
		}
		const bool automatedNow = is_automated(*bridge::doc_of(lane));
		lane.collection->notifyParamModifiedInSomeWay(lane, {.before = oldValue,
		                                                     .after = oldValue,
		                                                     .automation_changed = result.automationChanged,
		                                                     .automated_before = automatedBefore,
		                                                     .automated_now = automatedNow});
		return;
	}
	// the value the region kernel wrote
	const int32_t written = result.played;
	const bool keeps = result.currentValueEffect == RegionCurrentValueEffect::Set;
	// What plays moved here, not by the snapshot: the player is told
	deluge::players::postPlayed(*lane.collection, lane.param_id, deluge::players::PlayerCommand::Kind::TEMPORARY,
	                            written, 0, keeps);
	bool automatedNow = is_automated(*bridge::doc_of(lane));
	lane.collection->notifyParamModifiedInSomeWay(lane, {.before = oldValue,
	                                                     .after = written,
	                                                     .automation_changed = result.automationChanged,
	                                                     .automated_before = automatedBefore,
	                                                     .automated_now = automatedNow,
	                                                     .keeps_interpolation = keeps});
}

namespace {
/// Whether deleting @p lane's automation reveals a clip value of its own: a lane of relative nodes in a space with clip
/// values (engine params and MIDI CCs), not tempo's absolute lane or an expression or arp lane's live value.
bool reveals_clip_value(const bridge::LaneTarget& lane) {
	if (bridge::doc_of(lane)->absolute_nodes) {
		return false;
	}
	const std::optional<project::ParamAddress> address = bridge::address_of(lane);
	return address && address->space != project::ParamSpace::EXPRESSION && address->space != project::ParamSpace::ARP;
}
} // namespace

// action is optional. If you don't supply it, consequences won't be recorded
namespace {

/// @brief delete_automation(): the nodes into @p action's record where given, or through the recording kernel into
///        @p record where given.
void clear_lane(const bridge::LaneTarget& lane, Action* action, std::optional<project::LaneRecord>* record,
                bool shouldNotify, std::optional<int32_t> value_after) {
	if (lane.song != nullptr) {
		deluge::modulation::commitRecording(*lane.song); // nothing recorded lands after the delete
	}
	project::DocAutoParam& doc = *bridge::doc_of(lane);
	const bool wasAutomated = is_automated(doc);
	const int32_t shownBefore = shown(lane); // what showed, before the automation goes
	// The lane reveals the clip value under its curve (#5425's layered editing): the nodes go, the clip value stays. A
	// lane with no clip value apart from what it plays (tempo's absolute nodes, an expression or arp lane) keeps the
	// value it showed, as stripAutomationKeeping() does. Either way the base is what the player that follows the
	// cleared lane plays and what a set no player plays reads, so the two agree.
	const project::LaneFrame frame = deluge::bridge::frame_of(lane);
	const bool keeps_shown = wasAutomated && !reveals_clip_value(lane);
	if (record != nullptr) {
		const int64_t clip_after =
		    value_after   ? project::add_saturating(int64_t{*value_after}, -int64_t{frame.baseline})
		    : keeps_shown ? project::add_saturating(int64_t{shownBefore}, -int64_t{frame.baseline})
		                  : doc.clip_offset;
		*record = project::clear_recorded(doc, clip_after);
	}
	else {
		auto& nodesRef = doc.write_nodes();
		if (action) {
			action->recordParamChangeIfNotAlreadySnapshotted(lane, true); // takes the nodes, where it records
		}
		nodesRef.clear();
		if (keeps_shown) {
			project::set_base(doc, frame.baseline, shownBefore);
		}
	}
	const int32_t base = project::base_value(frame.baseline, *bridge::doc_of(lane));
	if (!deluge::memory::onRenderTier()) {
		deluge::modulation::postLaneCommand(lane, {.kind = deluge::modulation::LaneCommand::Kind::CLEAR}, 0);
		if (wasAutomated) {
			deluge::modulation::postLaneCommand(
			    lane, {.kind = deluge::modulation::LaneCommand::Kind::BASE, .value = base}, 0);
		}
	}

	if (!deluge::memory::onRenderTier()) {
		deluge::players::postPlayed(*lane.collection, lane.param_id,
		                            deluge::players::PlayerCommand::Kind::CANCEL_OVERRIDES, 0);
	}

	if (shouldNotify && wasAutomated) {
		lane.collection->notifyParamModifiedInSomeWay(as_notified(lane), {.before = shownBefore,
		                                                                  .after = shown(lane),
		                                                                  .automation_changed = true,
		                                                                  .automated_before = true,
		                                                                  .automated_now = false});
	}
}

} // namespace

void delete_automation(const bridge::LaneTarget& lane, Action* action, bool shouldNotify) {
	clear_lane(lane, action, nullptr, shouldNotify, std::nullopt);
}

std::optional<project::LaneRecord> delete_automation_recorded(const bridge::LaneTarget& lane, bool shouldNotify,
                                                              std::optional<int32_t> value_after) {
	std::optional<project::LaneRecord> record;
	clear_lane(lane, nullptr, &record, shouldNotify, value_after);
	return record;
}

void override_from_now(const bridge::LaneTarget& lane) {
	// While recording, the latch drifts back on an overridden lane: it writes the lane's working copy
	if (playbackHandler.recording != RecordingMode::OFF && !deluge::memory::onRenderTier()) {
		(void)deluge::modulation::makeWorkingCopy(lane, deluge::modulation::kNodesPerRecordedWrite);
	}
}

/// Whether the param interpolates in float (tempo): those that need more accuracy or have a small value range.
bool use_float_interpolation(const bridge::LaneTarget& lane) {
	return deluge::modulation::params::interpolates_with_float(lane.kind, lane.param_id);
}

void set_value_possibly_for_region(const bridge::LaneTarget& lane, int32_t value, int32_t pos, int32_t length,
                                   project::Interpolation interpolation, bool mayDeleteNodesInLinearRun) {
	if (length && lane.timeline != nullptr) {
		set_value_for_region(lane, pos, length, value, interpolation);
	}
	else {
		set_current_value_from_user(lane, value, true, -1, mayDeleteNodesInLinearRun);
	}
}

// For MPE when a note gets deleted, and we want to just simply delete nodes and let previous ones' value spill into
// this area.
void delete_nodes_within_region(const bridge::LaneTarget& lane, int32_t pos, int32_t length, int32_t loop_length) {
	deluge::modulation::endTake(*lane.collection); // no command the render makes to a working copy
	// The wiring (Action, whole-loop deleteAutomation, notify) stays here; only the partial region erase is
	// forwarded to the DOM kernel (with a value sync, since it may zero base when nothing remains).
	if (!is_automated(*bridge::doc_of(lane))) {
		return;
	}
	const int32_t oldValue = shown(lane); // what plays: the player's, where one plays it
	int32_t after = oldValue;             // the value the delete leaves
	int32_t effectiveLength = loop_length;
	Action* action = actionLogger.getNewAction(ActionType::NOTE_EDIT, ActionAddition::ALLOWED);
	if (length >= effectiveLength) {
		delete_automation(lane, action); // whole loop — keep the engine's own snapshot/notify path
	}
	else {
		if (action) {
			action->recordParamChangeIfNotAlreadySnapshotted(lane, false);
		}
		deluge::project::DocAutoParam* doc = bridge::doc_of(lane);
		deluge::project::set_base(*doc, deluge::bridge::frame_of(lane).baseline,
		                          oldValue); // the value playing becomes the base
		deluge::project::deleteNodesWithinRegion(deluge::bridge::frame_of(lane), *doc, pos, length, effectiveLength);
		// the base, or 0 where the delete emptied the lane (the kernel's MPE safety)
		after = deluge::project::base_value(deluge::bridge::frame_of(lane).baseline, *doc);
	}
	// The whole loop's automation went (the value is unchanged), or the value playing became the base
	lane.collection->notifyParamModifiedInSomeWay(as_notified(lane),
	                                              {.before = oldValue,
	                                               .after = after,
	                                               .automation_changed = true,
	                                               .automated_before = true,
	                                               .automated_now = is_automated(*bridge::doc_of(lane))});
}

void set_value_for_region(const bridge::LaneTarget& lane, uint32_t pos, uint32_t length, int32_t value,
                          project::Interpolation interpolation, ActionType actionType) {
	deluge::modulation::endTake(*lane.collection); // no command the render makes to a working copy
	deluge::project::DocAutoParam& doc = *bridge::doc_of(lane);
	auto& nodesRef = doc.nodes();

	const int32_t oldValue = shown(lane); // what plays: the player's, where one plays it
	bool automatedBefore = is_automated(doc);
	bool automationChanged = false;

	int32_t after = oldValue; // the value the write leaves (the base it takes, where it takes one)
	bool keeps = false;       // whether that value carries on interpolating

	int32_t firstI, mostRecentI;

	int32_t effectiveLength = bridge::lane_timing(lane).loop_length;

	// If the user is holding down a pad for an extended NoteRow, which is beyond the length of the Clip, and they're
	// trying to edit this Param for the Clip, well that can't happen because they're then trying to edit beyond the
	// length that this automation may exist within.
	if (pos >= effectiveLength) {
		return;
	}

	Action* action = actionLogger.getNewAction(actionType, ActionAddition::ALLOWED);

	if (action) {
		action->recordParamChangeIfNotAlreadySnapshotted(lane);
	}

	// First, special case if our region covers the whole NoteRow / Clip / TimelineCounter
	if (length == effectiveLength) {
		if (is_automated(doc)) {
			delete_automation(lane, action);
		}
		else {
			if (action) {
				action->recordParamChangeIfNotAlreadySnapshotted(lane, false);
			}
		}
		project::set_base(*bridge::doc_of(lane), deluge::bridge::frame_of(lane).baseline, value);
		after = value;
		keeps = true;
	}

	// Or, normal case
	else {

#if ENABLE_SEQUENTIALITY_TESTS
		// drbourbon got, when check was inside homogenizeRegion(). Now trying to work out where that came from.
		// March 2022. Sven got, oddly while editing note velocity. Then again by "Adding some snares while playing".
		nodesRef.testSequentiality("E441");
#endif

		const bool clockActive = playbackHandler.isEitherClockActive();
		bool inRegionNow = false;
		{
			// The region's first index is compared with the playhead's below: one section, so a render-side record
			// write cannot move the nodes between them.
			AudioExcludedSection section;
			firstI = homogenize_region(lane, pos, length, value, interpolation.ramp_in, interpolation.ramp_out,
			                           effectiveLength, false);

			if (firstI == -1) {
				return;
			}

			if (clockActive) {
				// If we're in the region right now...
				// Read inside the section: the live position moves with the render.
				const deluge::bridge::LaneTiming timing = bridge::lane_timing(lane);
				mostRecentI = nodesRef.firstAtOrAfter(timing.live_pos + !timing.reversed) - 1;
				if (mostRecentI == -1) {
					mostRecentI = std::ssize(nodesRef) - 1;
				}
				inRegionNow = mostRecentI == firstI;
			}
		}

		automationChanged = true;

		if (!clockActive || inRegionNow) {
			after = value;
			keeps = !clockActive;
			if (reveals_clip_value(lane)) {
				// The lane is automated now: the value written plays as the curve's, the clip value under it kept, as
				// the region kernel does (#5425's setCurrentValueBasicForSetup); the player is told
				deluge::players::postPlayed(*lane.collection, lane.param_id,
				                            deluge::players::PlayerCommand::Kind::TEMPORARY, value, 0, keeps);
			}
			else {
				// A lane whose value is its base (tempo's absolute nodes, an expression or arp lane): it takes it
				project::set_base(*bridge::doc_of(lane), deluge::bridge::frame_of(lane).baseline, value);
			}
		}
		else if (lane.address) {
			view.notifyParamAutomationOccurred(deluge::project::OwnerKey::of(*lane.address));
		}
	}

	// Resolved again: the automation delete commits the take, which may have moved the lane's store.
	// The base taken (the playhead outside an edited region leaves it, and the player its automation: nothing posted)
	lane.collection->notifyParamModifiedInSomeWay(lane, {.before = oldValue,
	                                                     .after = after,
	                                                     .automation_changed = automationChanged,
	                                                     .automated_before = automatedBefore,
	                                                     .automated_now = is_automated(*bridge::doc_of(lane)),
	                                                     .keeps_interpolation = keeps});
}

// Returns index of leftmost node of region, or -1 if error
int32_t homogenize_region(const bridge::LaneTarget& lane, int32_t startPos, int32_t length, int32_t startValue,
                          bool interpolateLeftNode, bool interpolateRightNode, int32_t effectiveLength, bool reversed,
                          int32_t posAtWhichClipWillCut) {
	// Forward to the DOM kernel. recordingLinearly is a Clip's: the song as a timeline is not one, and never reaches
	// the forward-wrap branch that reads the flag (its effectiveLength is 2147483647), so false is right there.
	bool recordingLinearly = false;
	if (lane.timeline != nullptr && lane.timeline != static_cast<TimelineCounter*>(lane.song)) {
		recordingLinearly = static_cast<Clip*>(lane.timeline)->getCurrentlyRecordingLinearly();
	}
	deluge::project::DocAutoParam& doc = *bridge::doc_of(lane);
	freeze_on_rejected_region(doc, startPos, length, reversed, posAtWhichClipWillCut);
	return deluge::project::homogenizeRegion(deluge::bridge::frame_of(lane), doc, startPos, length, startValue,
	                                         interpolateLeftNode, interpolateRightNode, effectiveLength, reversed,
	                                         recordingLinearly, posAtWhichClipWillCut);
}

// The reason for specifying whether we're reversing is that at the exact pos of a non-interpolating node, where the
// value abruptly changes, well whether we want the value to the left or the right depends on which direction we're
// going.
int32_t value_at_pos(const bridge::LaneTarget& lane, uint32_t pos, int32_t loop_length, bool reversed) {
	// Forward to the DOM read kernel. getLoopLength() is safe to fetch eagerly (a length, not a null-deref;
	// processCurrentPos already reads it unconditionally). The kernel special-cases the infinite length
	// (2147483647).
	return deluge::project::getValueAtPos(lane_view_of(lane), pos, loop_length, reversed);
}

void grab_value_from_pos(const bridge::LaneTarget& lane, uint32_t pos, int32_t loop_length, int32_t before) {
	deluge::playback::notePositionWrite();
	const project::LaneView played = lane_view_of(lane);
	if (deluge::players::Binding* binding = lane.collection->binding()) {
		binding->grabbed(*lane.collection, lane.param_id, static_cast<int32_t>(pos), loop_length);
	}
	else {
		lane.collection->notePositioned(static_cast<int32_t>(pos), loop_length, false);
	}
	// The grab's value, from the lane (from what played before, not the cursor)
	deluge::project::lane_play::PlayState grabbed{.value = before};
	if (deluge::project::lane_play::grab(played, grabbed, static_cast<int32_t>(pos), loop_length)) {
		// A grab leaves the interpolation as it is (the kernel's contract): the player's slope carries on
		lane.collection->notifyParamModifiedInSomeWay(as_notified(lane), {.before = before,
		                                                                  .after = grabbed.value,
		                                                                  .automation_changed = false,
		                                                                  .automated_before = true,
		                                                                  .automated_now = true,
		                                                                  .keeps_interpolation = true});
	}
}

void set_play_pos(const bridge::LaneTarget& lane, uint32_t pos, int32_t loop_length, bool reversed) {
	deluge::playback::notePositionWrite();
	const project::LaneView played = lane_view_of(lane);
	const int32_t before = shown(lane); // what played, before the player is told
	const deluge::project::lane_play::Context where{
	    .pos = static_cast<int32_t>(pos),
	    .length = played.empty() ? 0 : loop_length,
	    .reversed = reversed,
	    .float_interpolation = !played.empty() && use_float_interpolation(lane),
	    .now = AudioEngine::audioSampleTimer,
	};
	// The seek's value and slope, from the lane alone (a seek derives both from it: nothing prior is read)
	deluge::project::lane_play::PlayState sought{};
	const bool moved = deluge::project::lane_play::seek(played, sought, where); // a lane with no nodes moves nothing
	// The player plays from where the playhead now is, as the manager does
	if (deluge::players::Binding* binding = lane.collection->binding()) {
		binding->sought(*lane.collection, lane.param_id, where);
	}
	else if (moved) {
		lane.collection->notePositioned(static_cast<int32_t>(pos), loop_length, reversed);
	}
	if (moved) {
		lane.collection->notifyParamModifiedInSomeWay(as_notified(lane),
		                                              {.before = before,
		                                               .after = sought.value,
		                                               .automation_changed = false,
		                                               .automated_before = true,
		                                               .automated_now = true,
		                                               .keeps_interpolation = sought.interpolating()});
	}
}

void trim_to_length(const bridge::LaneTarget& lane, uint32_t newLength, Action* action, int32_t loop_length) {
	// Nothing to do with no nodes, or with the final node within the new length: the lane is not written
	const auto& held = bridge::doc_of(lane)->nodes();
	if (held.empty() || held[held.size() - 1].pos < static_cast<int32_t>(newLength)) {
		return;
	}
	// The lane's node store.
	auto& nodesRef = bridge::doc_of(lane)->write_nodes();

	// The trim, the snapshot swap and the node at 0 are one section: the render never sees the nodes stolen but not
	// replaced, or a node at 0 not yet placed.
	deluge::project::EditGuard guard{deluge::project::ModelEdit::NODE_KERNEL};

	// To ensure that the effective value at pos 0 remains the same even after earlier nodes deleted, we might need to
	// add a new, non-interpolating node there.
	bool needNewNodeAt0 = nodesRef.tryGet(0)->pos; // Deactivated for now: it needs the lane's
	                                               // timeline here.
	int32_t oldValueAt0;
	if (needNewNodeAt0) {
		oldValueAt0 = value_at_pos(lane, 0, loop_length);
	}

	int32_t newNumNodes = nodesRef.firstAtOrAfter(newLength);

	if (ALPHA_OR_BETA_VERSION && newNumNodes >= std::ssize(nodesRef)) {
		FREEZE_WITH_ERROR("E315");
	}

	// If still at least 2 nodes afterwards (1 is not allowed, actually wait it is now but let's keep this safe for
	// now)...
	if (newNumNodes >= 2) {

		// If no action, just basic trim
		if (!action) {
basicTrim: {
	int32_t numToDelete = std::ssize(nodesRef) - newNumNodes; // Will always be >= 1
	nodesRef.erase(nodesRef.begin() + newNumNodes, nodesRef.begin() + newNumNodes + numToDelete);
}

addNewNodeAt0IfNecessary:
			if (needNewNodeAt0) {
				Error error = deluge::error_of(nodesRef.insertAt(0));
				if (error == Error::NONE) { // Should be fine cos we just deleted some, so some free RAM
					deluge::project::RelativeParamNode& newNode = nodesRef[0];
					newNode.pos = 0;
					deluge::project::set_node_value(deluge::bridge::frame_of(lane).baseline, *bridge::doc_of(lane),
					                                newNode, oldValueAt0);
					newNode.set_interpolated(false);
				}
			}
		}

		// Or if action...
		else {

			// If action already has a backed up snapshot for this param, can still just do a basic trim
			const std::optional<deluge::project::ParamAddress> address = bridge::address_of(lane);
			if (!address || action->containsConsequenceParamChange(*address)) {
				goto basicTrim;

				// Or, if we need to snapshot, work with that
			}
			else {
				ParamNodeVector newNodes;
				Error error = deluge::error_of(newNodes.insertAt(0, newNumNodes));
				if (error != Error::NONE) {
					goto basicTrim;
				}

				for (int32_t i = 0; i < newNumNodes; i++) {
					newNodes[i] = nodesRef[i];
				}

				// We've kept the original Nodes separate in memory, so can steal them into an undo-accessible snapshot
				action->recordParamChangeDefinitely(lane, true); // Steal

				// And, need to swap the new Nodes in
				nodesRef.swap(newNodes);

				goto addNewNodeAt0IfNecessary;
			}
		}
	}

	// Or if no nodes afterwards
	else {
		// The value playing lives with the nodes, so deleting or stealing them would drop it to the clip value. Keep
		// what's playing, as the clip value (#5425).
		const int32_t held = shown(lane);
		if (action) {
			action->recordParamChangeIfNotAlreadySnapshotted(lane, true); // Steal
		}
		nodesRef.clear(); // Delete them - either if no action, or if the above chose not to steal them.
		deluge::project::set_clip_value(*bridge::doc_of(lane), deluge::bridge::frame_of(lane).baseline, held);
	}
}

void swap_state(const bridge::LaneTarget& lane, AutoParamState* state) {
	deluge::modulation::endTake(*lane.collection); // no command the render makes to a working copy
	// The lane's node store.
	const project::NodeStateId held_state = bridge::doc_of(lane)->node_state();
	auto& nodesRef = bridge::doc_of(lane)->write_nodes();
	bool automatedBefore = is_automated(*bridge::doc_of(lane));
	if (state->node_state) {
		bridge::doc_of(lane)->restore_node_state(*std::exchange(state->node_state, held_state));
	}

	// What plays now (the player's, where one plays the lane): the value a redo puts back, and the change's old value
	const int32_t oldValueHere = shown(lane);
	const int32_t restoredValue = state->value; // the value the undo (or redo) puts back
	state->value = oldValueHere;
	std::swap(bridge::doc_of(lane)->clip_offset, state->clip_offset);
	nodesRef.swap(state->nodes);

	bool automatedNow = is_automated(*bridge::doc_of(lane));

	// The restored value: what the player playing the set plays now; a set no player plays has no transient state, so
	// what it shows once restored (P5-4a2c2a). It plays from now, its interpolation stopped.
	const int32_t restored = lane.collection->binding() != nullptr ? restoredValue : shown(lane);
	lane.collection->notifyParamModifiedInSomeWay(lane, {.before = oldValueHere,
	                                                     .after = restored,
	                                                     .automation_changed = true,
	                                                     .automated_before = automatedBefore,
	                                                     .automated_now = automatedNow});
}

void paste(const bridge::LaneTarget& lane, int32_t startPos, int32_t endPos, float scaleFactor,
           CopiedParamAutomation* copiedParamAutomation, bool isPatchCable, int32_t loop_length) {
	// The lane's node store.
	auto& nodesRef = bridge::doc_of(lane)->write_nodes();

	bool automatedBefore = is_automated(*bridge::doc_of(lane));
	const int32_t shownBefore = shown(lane); // what showed, before the nodes land
	int32_t effectiveLength = loop_length;
	// Nothing of a region starting at or past the end lands within it, and the values kept at its edges would go past
	// the end, at startPos - 1, or wrap round into automation the paste does not cover (#5425's f751ab258)
	if (startPos >= effectiveLength) {
		return;
	}
	int32_t wrappedEndPos = endPos % effectiveLength;
	bool overwrittingEntireRegion = startPos == 0 && endPos >= effectiveLength;

	// Nothing to paste - and nodes[0] is dereferenced below.
	if (copiedParamAutomation->nodes == nullptr || copiedParamAutomation->numNodes == 0) {
		if constexpr (ALPHA_OR_BETA_VERSION) {
			FREEZE_WITH_ERROR("E453");
		}
		return;
	}
	{
		// The region is cleared, edged and filled at indexes worked out along the way: one section, so the render never
		// sees a node half placed.
		deluge::project::EditGuard guard{deluge::project::ModelEdit::NODE_KERNEL};

		// Save the current value at the start and end of the region w'ere pasting in to, before we start messing with
		// it.
		int32_t startValue = value_at_pos(lane, startPos, loop_length);
		int32_t endValue = value_at_pos(lane, wrappedEndPos, loop_length);

		// Clear out any nodes that already exiset in the region we're pasting in to
		int32_t iDeleteBegin = nodesRef.firstAtOrAfter(startPos);
		int32_t iDeleteEnd = nodesRef.firstAtOrAfter(endPos);
		int32_t numToDelete = iDeleteEnd - iDeleteBegin;
		if (numToDelete > 0) {
			nodesRef.erase(nodesRef.begin() + iDeleteBegin, nodesRef.begin() + iDeleteBegin + numToDelete);
		}

		// Make sure that automation data before the paste region starts and after it ends aligns with what we're about
		// to put there
		if (!overwrittingEntireRegion) {
			// The copied parameter automation always has a node at t=0, if that doesn't match the existing content we
			// need to insert a node right before it to preserve the automation before the paste.
			if (startValue != copiedParamAutomation->nodes[0].value) {
				int32_t ticksBeforeStart = 1;
				int32_t resetPos = (ticksBeforeStart > startPos) ? (effectiveLength + startPos) - ticksBeforeStart
				                                                 : (startPos - ticksBeforeStart);
				int32_t resetI = nodesRef.firstAtOrAfter(resetPos);
				deluge::project::RelativeParamNode* resetNode = nodesRef.tryGet(resetI);

				if (resetNode == nullptr || resetNode->pos != resetPos) {
					bool previousNodeInterpolated = resetNode != nullptr ? resetNode->interpolated() : true;
					auto error = deluge::error_of(nodesRef.insertAt(resetI));
					if (error != Error::NONE) {
						return;
					}

					resetNode = &nodesRef[resetI];
					resetNode->pos = resetPos;
					resetNode->set_interpolated(previousNodeInterpolated);
				}

				deluge::project::set_node_value(deluge::bridge::frame_of(lane).baseline, *bridge::doc_of(lane),
				                                *resetNode, startValue);
			}

			// If the final node does not match the value at the end position, we need to insert a node.
			ParamNode const& finalNode = copiedParamAutomation->nodes[copiedParamAutomation->numNodes - 1];
			if (endValue != finalNode.value) {
				int32_t resetPos = 0;
				// The copied automation has a node that will overlap, need to insert 1-past-the-end
				if (finalNode.pos == endPos - startPos) {
					// wrappedEndPos+1 is always within the sequence length since a sequence length of 0 or 1 is
					// probably super broken in other places.
					resetPos = wrappedEndPos + 1;
				}
				else {
					resetPos = wrappedEndPos;
				}

				int32_t resetI = nodesRef.firstAtOrAfter(resetPos);
				deluge::project::RelativeParamNode* resetNode = nodesRef.tryGet(resetI);

				if (!resetNode || resetNode->pos != resetPos) {
					auto error = deluge::error_of(nodesRef.insertAt(resetI));
					if (error != Error::NONE) {
						return;
					}

					resetNode = &nodesRef[resetI];
					resetNode->pos = resetPos;
					resetNode->set_interpolated(finalNode.interpolated);
				}

				deluge::project::set_node_value(deluge::bridge::frame_of(lane).baseline, *bridge::doc_of(lane),
				                                *resetNode, endValue);
			}
		}

		// Ok now paste the stuff
		int32_t minPos = 0;

		int32_t maxPos = std::min(endPos, effectiveLength);

		for (int32_t n = 0; n < copiedParamAutomation->numNodes; n++) {

			ParamNode* nodeSource = &copiedParamAutomation->nodes[n];

			int32_t newPos = startPos + (int32_t)roundf((float)nodeSource->pos * scaleFactor);

			// Make sure that with dividing and rounding, we're not overlapping the previous node - or past the end of
			// the screen / Clip
			if (newPos < minPos || newPos >= maxPos) {
				continue;
			}

			int32_t nodeDestI = nodesRef.insertSorted(newPos).value_or(-1);
			deluge::project::RelativeParamNode* nodeDest = nodesRef.tryGet(nodeDestI);
			if (!nodeDest) {
				return;
			}

			deluge::project::set_node_value(deluge::bridge::frame_of(lane).baseline, *bridge::doc_of(lane), *nodeDest,
			                                isPatchCable ? nodeSource->value >> 1 : nodeSource->value);
			nodeDest->set_interpolated(nodeSource->interpolated);

			minPos = newPos + 1;
		}
	}

	nodesRef.testSequentiality("E440");

	lane.collection->notifyParamModifiedInSomeWay(
	    as_notified(lane), deluge::model::LaneChange{.before = shownBefore,
	                                                 .after = shown(lane),
	                                                 .automation_changed = true,
	                                                 .automated_before = automatedBefore,
	                                                 .automated_now = is_automated(*bridge::doc_of(lane))});
}

void copy(const bridge::LaneTarget& lane, int32_t startPos, int32_t endPos,
          CopiedParamAutomation* copiedParamAutomation, bool isPatchCable, int32_t loop_length) {
	// The lane's node store.
	auto& nodesRef = bridge::doc_of(lane)->nodes();

	// And if any of them are in the right zone...
	int32_t startI = nodesRef.firstAtOrAfter(startPos);
	int32_t endI = nodesRef.firstAtOrAfter(endPos);

	copiedParamAutomation->width = endPos - startPos;

	copiedParamAutomation->numNodes = endI - startI;

	bool insertingExtraNodeAtStart = false;

	if (copiedParamAutomation->numNodes) {
		if (nodesRef[startI].pos != startPos) {
			insertingExtraNodeAtStart = true;
			copiedParamAutomation->numNodes++;
		}
	}

	if (copiedParamAutomation->numNodes > 0) {
		// Allocate some memory for the nodes
		if (copiedParamAutomation->nodes != nullptr) {
			deluge::memory::dealloc(copiedParamAutomation->nodes);
		}

		copiedParamAutomation->nodes =
		    (ParamNode*)deluge::memory::alloc_sdram(sizeof(ParamNode) * copiedParamAutomation->numNodes);

		if (!copiedParamAutomation->nodes) {
			copiedParamAutomation->numNodes = 0;
			deluge::base::notify::notice(Error::INSUFFICIENT_RAM);
			return;
		}

		int32_t n = 0;

		if (insertingExtraNodeAtStart) {
			ParamNode* newNode = &copiedParamAutomation->nodes[n];
			newNode->pos = 0;
			newNode->value = project::wide_value_at_pos(lane_view_of(lane), startPos, loop_length);
			newNode->interpolated = false;

			if (isPatchCable) {
				newNode->value = project::cable_to_param_value(newNode->value);
			}

			n++;
		}

		// Fill in all the Nodes' details
		int32_t readingNodeI = startI;

		for (; n < copiedParamAutomation->numNodes; n++) {
			const deluge::project::RelativeParamNode& nodeToCopy = nodesRef[readingNodeI];
			ParamNode* newNode = &copiedParamAutomation->nodes[n];

			*newNode = {.pos = nodeToCopy.pos - startPos,
			            .value = deluge::project::node_value(deluge::bridge::frame_of(lane).baseline,
			                                                 *bridge::doc_of(lane), nodeToCopy),
			            .interpolated = nodeToCopy.interpolated()};

			if (isPatchCable) {
				newNode->value = project::cable_to_param_value(newNode->value);
			}

			readingNodeI++;
		}
	}
}

/// this is used in arranger view to delete time between automation nodes (shift + <>)
void delete_time(const bridge::LaneTarget& lane, int32_t startPos, int32_t lengthToDelete, int32_t loop_length) {
	// Forward to the DOM kernel (the revertability Action is handled by the caller).
	deluge::project::deleteTime(*bridge::doc_of(lane), startPos, lengthToDelete, loop_length);
}

// Offset must be either 1 or -1.
void move_region_horizontally(const bridge::LaneTarget& lane, int32_t pos, int32_t length, int32_t offset,
                              int32_t lengthBeforeLoop, Action* action) {
	deluge::modulation::endTake(*lane.collection); // no command the render makes to a working copy
	// The Action-snapshot wiring stays here; the node mutation is forwarded to the DOM kernel. The empty-gate stays
	// here so we don't snapshot an Action when there's nothing to move.
	if (bridge::doc_of(lane)->nodes().empty()) {
		return;
	}
	if (action) {
		action->recordParamChangeDefinitely(lane, false);
	}
	deluge::project::moveRegionHorizontally(*bridge::doc_of(lane), pos, length, offset, lengthBeforeLoop);
}

void nudge_non_interpolating_nodes_at_pos(const bridge::LaneTarget& lane, int32_t pos, int32_t offset,
                                          int32_t lengthBeforeLoop, Action* action) {
	// The Action snapshot fires whenever a node exists at pos, regardless of whether the node is interpolated;
	// forward the node mutation to the DOM kernel.
	if (action && bridge::doc_of(lane)->write_nodes().find_key(pos) != bridge::doc_of(lane)->nodes().end()) {
		action->recordParamChangeDefinitely(lane, false);
	}
	deluge::project::nudgeNonInterpolatingNodesAtPos(*bridge::doc_of(lane), pos, offset, lengthBeforeLoop);
}

void steal_nodes(const bridge::LaneTarget& lane, int32_t pos, int32_t regionLength, int32_t loopLength, Action* action,
                 StolenParamNodes* stolenNodeRecord) {
	deluge::modulation::endTake(*lane.collection); // no command the render makes to a working copy
	// The lane's node store.
	auto& nodesRef = bridge::doc_of(lane)->write_nodes();

	// The indexes found here are read from and erased at below: one section.
	deluge::project::EditGuard guard{deluge::project::ModelEdit::NODE_KERNEL};
	int32_t stopAt = pos + regionLength;
	int32_t durationAfterWrap = (stopAt - loopLength);

	int32_t searchTerms[2];
	searchTerms[0] = pos;
	searchTerms[1] = stopAt;
	int32_t resultingIndexes[2];

	nodesRef.searchDual(searchTerms, resultingIndexes);

	int32_t numNodesToStealBeforeWrap = resultingIndexes[1] - resultingIndexes[0];

	int32_t numNodesToStealAfterWrap = 0;

	if (durationAfterWrap > 0) {
		numNodesToStealAfterWrap = nodesRef.firstAtOrAfter(durationAfterWrap);
	}

	if (stolenNodeRecord) {
		int32_t numNodesToStealTotal = numNodesToStealBeforeWrap + numNodesToStealAfterWrap;

		if (numNodesToStealTotal) {

			if (action) {
				action->recordParamChangeIfNotAlreadySnapshotted(lane);
			}

			void* memory = deluge::memory::alloc_fast(numNodesToStealTotal * sizeof(ParamNode));
			if (memory) {
				ParamNode* stolenNodes = (ParamNode*)memory;
				stolenNodeRecord->nodes = stolenNodes;
				stolenNodeRecord->num = numNodesToStealTotal;

				int32_t sourceI = resultingIndexes[0];
				int32_t stopAtI = resultingIndexes[1];
				int32_t destI = 0;
				// Whether the second pass (the nodes after the wrap, at the start of the array) has been done. It
				// can't be inferred from stopAtI, an index, against numNodesToStealAfterWrap, a count: the two are
				// equal whenever the first pass ends at that index.
				bool doneAfterWrap = false;

goAgain:
				while (sourceI < stopAtI) {
					const deluge::project::RelativeParamNode& source = nodesRef[sourceI];
					stolenNodes[destI] = {.pos = source.pos,
					                      .value = deluge::project::node_value(deluge::bridge::frame_of(lane).baseline,
					                                                           *bridge::doc_of(lane), source),
					                      .interpolated = source.interpolated()};

					stolenNodes[destI].pos -= pos;
					if (stolenNodes[destI].pos < 0) {
						stolenNodes[destI].pos += loopLength;
					}

					sourceI++;
					destI++;
				}

				if (!doneAfterWrap) {
					doneAfterWrap = true;
					sourceI = 0;
					stopAtI = numNodesToStealAfterWrap;
					goto goAgain;
				}
			}
		}
	}

	// Now actually delete the source Nodes
	if (numNodesToStealBeforeWrap) {
		nodesRef.erase(nodesRef.begin() + resultingIndexes[0],
		               nodesRef.begin() + resultingIndexes[0] + numNodesToStealBeforeWrap);
	}

	if (numNodesToStealAfterWrap) {
		nodesRef.erase(nodesRef.begin() + 0, nodesRef.begin() + 0 + numNodesToStealAfterWrap);
	}

	nodesRef.testSequentiality("E424");
}

void insert_stolen_nodes(const bridge::LaneTarget& lane, int32_t pos, int32_t regionLength, int32_t loopLength,
                         Action* action, StolenParamNodes* stolenNodeRecord) {
	deluge::modulation::endTake(*lane.collection); // no command the render makes to a working copy
	// The lane's node store.
	auto& nodesRef = bridge::doc_of(lane)->write_nodes();

	bool wasAutomatedBefore = is_automated(*bridge::doc_of(lane));
	const int32_t shownBefore = shown(lane); // what showed, before the nodes land

	if (action) {
		action->recordParamChangeIfNotAlreadySnapshotted(lane);
	}

	{
		// The clear and each node's insert and copy are one section: a copied node holds its stolen pos until it is
		// set.
		deluge::project::EditGuard guard{deluge::project::ModelEdit::NODE_KERNEL};
		// First, clear the area
		steal_nodes(lane, pos, regionLength, loopLength, action);

		// This is really inefficient.
		for (int32_t sourceI = 0; sourceI < stolenNodeRecord->num; sourceI++) {
			ParamNode* stolenNode = &stolenNodeRecord->nodes[sourceI];
			if (stolenNode->pos >= regionLength) {
				break; // If our destination region is shorter than that of the stolen nodes
			}
			int32_t destPos = stolenNode->pos + pos;
			if (destPos >= loopLength) {
				destPos -= loopLength;
			}

			int32_t destI = nodesRef.insertSorted(destPos).value_or(-1);
			if (destI == -1) {
				break;
			}
			deluge::project::RelativeParamNode& destNode = nodesRef[destI];
			destNode.pos = destPos;
			destNode.set_interpolated(stolenNode->interpolated);
			deluge::project::set_node_value(deluge::bridge::frame_of(lane).baseline, *bridge::doc_of(lane), destNode,
			                                stolenNode->value);
		}
	}

	lane.collection->notifyParamModifiedInSomeWay(
	    as_notified(lane), deluge::model::LaneChange{.before = shownBefore,
	                                                 .after = shown(lane),
	                                                 .automation_changed = true,
	                                                 .automated_before = wasAutomatedBefore,
	                                                 .automated_now = is_automated(*bridge::doc_of(lane))});

	nodesRef.testSequentiality("E423");
}

// Disregards a node that's right at pos.
// Maybe I ought to make this take cut-points into consideration... but I can't see a need yet...
int32_t distance_to_next_node(const bridge::LaneTarget& lane, int32_t pos, int32_t loop_length, bool reversed) {
	// Forward to the DOM read kernel, supplying the timeline context (loop length) it takes explicitly.
	return deluge::project::getDistanceToNextNode(*bridge::doc_of(lane), pos, loop_length, reversed);
}

} // namespace deluge::automation
