/*
 * Copyright © 2016-2023 Synthstrom Audible Limited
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

#include "modulation/automation/auto_param.h"
#include "project/automation_codec.h"

#include "definitions_cxx.hpp"
#include "dsp/core/fixed_point.h"
#include "gui/l10n/l10n.h"
#include "gui/views/automation_view.h"
#include "gui/views/view.h"
#include "hid/buttons.h"
#include "hid/display/display.h"
#include "hid/matrix/matrix_driver.h"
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

#define TIME_TO_INTERPOLATE_WITHIN 6615 // 150ms

// AutoParam is a pure interpolation cursor: it holds no node storage. Node data lives in the DOM, resolved per-op via
// the owner (ModelStackWithAutoParam::doc()). play_.value is the RT cursor.
AutoParam::AutoParam() = default;

AutoParam::AutoParam(AutoParam const& other) : play_{.value = other.play_.value} {
}

AutoParam& AutoParam::operator=(AutoParam const& other) {
	if (this == &other) {
		return *this;
	}
	play_ = deluge::project::lane_play::PlayState{.value = other.play_.value};
	return *this;
}

AutoParam::AutoParam(AutoParam&& other) noexcept : play_{other.play_} {
}

AutoParam& AutoParam::operator=(AutoParam&& other) noexcept {
	play_ = other.play_;
	return *this;
}

namespace {
/// The lane the render reads for a param nothing holds yet: no nodes, so it plays as unautomated. Constant-initialised,
/// so the render never runs a first-use guard to reach it.
constinit deluge::project::DocAutoParam g_unheldLane{};

/// @brief A patch cable's Q30 value as the param's Q31: doubled, held to 31 bits first, so its top is 2^31 − 2.
int32_t cable_node_value(int32_t value) {
	return as_clamp_then_shift<deluge::dsp::Q<31>>(deluge::dsp::Q<30>::from_raw(value)).raw();
}
} // namespace

namespace {
/// @brief The interaction tier's lane, checked against the render's lookup: the render must read the same lane, or a
/// playing edit would be missed.
deluge::project::DocAutoParam* sameAsRender([[maybe_unused]] ParamCollection& collection,
                                            [[maybe_unused]] int32_t paramId, deluge::project::DocAutoParam* lane) {
#if ALPHA_OR_BETA_VERSION
	if (lane != nullptr && collection.findDocParamForKey(paramId) != lane) {
		deluge::modulation::laneSplits++;
	}
#endif
	return lane;
}
} // namespace

// The DOM node store is resolved from the owner, by paramId; no engine object holds node storage. On the interaction
// tier every saved owner (song / audio clip / synth-kit clip-level / per-drum / expression / patch cables / MIDI CC)
// resolves via a stable `ParamAddress` in the project tree (`Song::resolveParam`); `deluge::edits::addressFor` builds
// that address from this ModelStack (the owner classification is shared with the Edit substrate). The engine fallback
// below serves only an unaddressable owner, whose nodes live in the engine collection's own store; it returns the same
// store the address would. The render resolves through the collection alone (`findDocParamForKey()`), which is the same
// storage an address resolves to.
deluge::project::DocAutoParam* ModelStackWithAutoParam::doc() const {
	// The render reads a lane where its collection keeps it: the tree's block once the owner is relocated, the
	// collection's own store before that (and always, for an MPE note row's lanes). It builds no address and reads no
	// tree map. Only the interaction tier relocates or changes that storage, each change in a section, so a lookup here
	// never sees one half made. A lane nothing holds yet reads as unautomated, and nothing writes it. A playhead move
	// on the interaction tier reads lanes the same way: it holds the render off, and must not relocate or allocate.
	if (deluge::memory::onRenderTier() || deluge::playback::MoveEffects::collecting()) {
		deluge::modulation::noteRenderModelRead();
		if (deluge::project::DocAutoParam* own = paramCollection->findDocParamForKey(paramId)) {
			return own;
		}
#if ALPHA_OR_BETA_VERSION
		// A write here would reach every lane nothing holds: counted, and undone.
		if (!g_unheldLane.nodes.empty() || g_unheldLane.current_value != 0) {
			deluge::modulation::unheldLaneWrites++;
			g_unheldLane.nodes.clear();
			deluge::project::set_base(g_unheldLane, 0);
		}
#endif
		return &g_unheldLane;
	}
	// Every interaction-tier access to a lane may be a write: its collection republishes at the next publish point if
	// the lane changed.
	deluge::modulation::markLanesChanged(*paramCollection);
	if (std::optional<deluge::project::ParamAddress> address = deluge::edits::addressFor(*this)) {
		if (deluge::project::DocAutoParam* resolved = song->project.resolveParam(*address)) {
			return sameAsRender(*paramCollection, paramId, resolved);
		}
	}
	// The owner's store isn't in the project tree yet (an owner made after load, whose collection is touched for the
	// first time): relocate it there, as load does, so it id-resolves like a saved owner. After this, every real owner
	// resolves through the project tree; the paramCollection fallback below is dead for them, surviving only as a
	// non-bricking net for genuinely unclassifiable owners (e.g. non-Sound drums).
	if (deluge::project::DocAutoParam* relocated = deluge::edits::relocateAndResolve(*this)) {
		return sameAsRender(*paramCollection, paramId, relocated);
	}
#if ALPHA_OR_BETA_VERSION
	// Lazy relocation id-addresses every real owner, so this fallback is expected to be dead. Tally each hit
	// (deluge::edits::docFallbackHits) and log the first (kind = the param collection's kind) so on-device smoke and
	// the host totality harness can confirm nothing residual reaches it. Not a FREEZE: a genuinely unclassifiable
	// owner (e.g. a non-Sound drum) may legitimately land here, and bricking on it is unacceptable.
	// Count as a real fallback only when the collection is on engine-inline storage. A tree-bound MIDI/cable
	// collection reaching docParamForId is legitimate lazy create-on-demand into the bound tree vector (a cc/cable
	// not yet mirrored), not an engine fallback, so it does not count against the totality gate.
	if (!paramCollection->domStoreIsExternal() && deluge::edits::docFallbackHits++ == 0) {
		D_PRINTLN("doc() engine fallback hit (kind=%d) — an owner is not id-addressed",
		          static_cast<int32_t>(paramCollection->getParamKind()));
	}
#endif
	return paramCollection->docParamForId(paramId);
}

deluge::project::LaneView ModelStackWithAutoParam::laneView() const {
	if (deluge::memory::onRenderTier()) {
		return paramCollection->playedLane(paramId);
	}
	return deluge::project::LaneView::of(*doc());
}

bool isUnheldLane(const deluge::project::DocAutoParam& lane) {
	return &lane == &g_unheldLane;
}

void AutoParam::init(deluge::project::DocAutoParam& doc) {
	doc.nodes.init();
}

void AutoParam::copyOverridingFrom(AutoParam* otherParam) {
	if (otherParam->play_.overriding) {
		play_.overriding = otherParam->play_.overriding;
		resetInterpolationIncrement();
	}
	play_.value = otherParam->play_.value;
}

// This is mostly for "expression" params, which we frequently want to bump back to 0 - often when there is no
// automation, or when playback is stopped.
void AutoParam::setCurrentValueWithNoReversionOrRecording(ModelStackWithAutoParam const* modelStack, int32_t value) {
	const int32_t oldValue = deluge::players::shownValue(*modelStack); // what plays: the player's, where one plays it
	if (deluge::memory::onRenderTier()) {
		// The render writes no model lane: it plays the value now. A lane being recorded takes it as the base of the
		// render's working copy; any other asks the interaction tier to make it the base. The base the render sees is
		// the published one, or, for a lane with no nodes, what it plays.
		const deluge::project::LaneView lane = modelStack->laneView();
		setPlayed(value);
		if (deluge::project::DocAutoParam* copy =
		        deluge::modulation::workingCopy(*modelStack->paramCollection, modelStack->paramId)) {
			deluge::project::set_base(*copy, value);
			deluge::modulation::noteWorkingCopyWritten(*copy);
		}
		else {
			deluge::modulation::requestLaneBase(*modelStack->paramCollection, modelStack->paramId,
			                                    lane.empty() ? oldValue : lane.base, value);
		}
		const bool automatedNow = isAutomated(lane);
		deluge::bridge::notify_modified(
		    *modelStack,
		    {.before = oldValue, .after = value, .automated_before = automatedNow, .automated_now = automatedNow});
		return;
	}
	setBase(*modelStack->doc(), value);
	deluge::modulation::postLaneCommand(deluge::bridge::target_of(*modelStack, std::nullopt),
	                                    {.kind = deluge::modulation::LaneCommand::Kind::BASE, .value = value}, 0);
	bool automatedNow = isAutomated(*modelStack->doc());
	deluge::bridge::notify_modified(
	    *modelStack,
	    {.before = oldValue, .after = value, .automated_before = automatedNow, .automated_now = automatedNow});
}

namespace {
// The regions deluge::project::homogenizeRegion() rejects. It bails on them in all builds; alpha/beta also freezes.
void freezeOnRejectedRegion([[maybe_unused]] const deluge::project::DocAutoParam& p, [[maybe_unused]] int32_t startPos,
                            [[maybe_unused]] int32_t length, [[maybe_unused]] bool reversed,
                            [[maybe_unused]] int32_t posAtWhichClipWillCut) {
#if ALPHA_OR_BETA_VERSION
	// Chasing "E433" / "GGGG" error (probably now largely solved - except got E435).
	if (length <= 0) {
		FREEZE_WITH_ERROR("E427");
	}
	else if (startPos < 0) {
		FREEZE_WITH_ERROR("E437");
	}
	else if (!p.nodes.empty() && p.nodes[0].pos < 0) {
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
} // namespace

// Clip not required, but if you don't supply it, you can't record anything.
// You can assume that this will always change the play_.value.
// livePos may be supplied as -1, meaning get it live. Or, you can override this by specifying one.
// The main purpose of mayDeleteNodesInLinearRun is so that it can be prevented from happening for MPE recording - even
// though MPE will normally interpolate for internal synths, we want to preserve the original MIDI as closely as
// possible in case they later switch it from Synth to MIDI output.
void AutoParam::setCurrentValueInResponseToUserInput(int32_t value, const deluge::bridge::LaneTarget& lane,
                                                     bool shouldLogAction, int32_t livePos,
                                                     bool mayDeleteNodesInLinearRun, bool doMPEMode) {
	if (lane.song != nullptr) {
		deluge::modulation::commitRecording(*lane.song); // what this reads includes what was recorded
	}
	// The undo log and the automation delete take an engine stack.
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithAutoParam* stack = deluge::bridge::stack_of(lane, memory);
	deluge::project::DocAutoParam& doc = *deluge::bridge::doc_of(lane);
	auto& nodesRef = doc.nodes;
	const int32_t oldValue = deluge::players::shownValue(*stack); // what plays: the player's, where one plays it
	bool automatedBefore = isAutomated(doc);
	bool automationChanged = false;
	bool recorded = false;      // the write went to the render as a recorded value
	uint32_t overrideSince = 0; // the override time the playing-over-nodes override takes, when it does
	stopInterpolating();

	bool isPlaying = (playbackHandler.isEitherClockActive() && !playbackHandler.ticksLeftInCountIn
	                  && (lane.timeline == nullptr || lane.timeline->isPlayingAutomationNow()));

	if (isPlaying) {

		// If recording...
		if (playbackHandler.recording != RecordingMode::OFF && lane.timeline != nullptr
		    && lane.timeline->armedForRecording) {

			// If in record mode and shift button held down, delete automation
			if (Buttons::isShiftButtonPressed()) {

				if (isAutomated(doc)) {
					Action* action =
					    actionLogger.getNewAction(ActionType::AUTOMATION_DELETE, ActionAddition::NOT_ALLOWED);
					deleteAutomation(action, stack);
					deluge::base::notify::notice(deluge::l10n::String::STRING_FOR_PARAMETER_AUTOMATION_DELETED);
				}
				return;
			}

			Action* action = actionLogger.step_for(ActionType::RECORD, deluge::playback::current_pass());

			const deluge::bridge::LaneTiming timing = deluge::bridge::lane_timing(lane);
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
				deleteAutomation(nullptr, stack);
				goto getOut;
			}

			// Ok, now we know we're gonna change stuff, so back up our state
			if (action) {
				action->recordParamChangeIfNotAlreadySnapshotted(stack, false);
			}

			// What the kernel reads beyond the lane's nodes, read here; what it decides from the nodes, the render
			// decides when it writes the event, so a second write before its next block sees the first.
			deluge::modulation::RecordEvent event{
			    .song = lane.song,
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
			event.deleteLinearRun =
			    mayDeleteNodesInLinearRun && !event.reversed && lane.collection->mayParamInterpolate(lane.param_id);
			// Wait, I can no longer see why this matters...
			event.backtrackingCouldLoopBack = timing.backtracking_could_loop_back;
			const std::optional<deluge::project::ParamAddress> address = deluge::edits::addressFor(*stack);
			// The render records into a copy of the lane it owns; the model hears at the next commit. Without a copy
			// the value is set, not recorded.
			const deluge::modulation::WorkingCopy made = deluge::modulation::makeWorkingCopy(
			    lane, deluge::modulation::kNodesPerRecordedWrite,
			    doMPEMode ? deluge::modulation::Hold::WRITES : deluge::modulation::Hold::TAKE);
			deluge::project::DocAutoParam* copy = made.copy;
			if (copy != nullptr) {
				AudioExcludedSection section;
				deluge::modulation::reserveForRecordedWrite(copy->nodes);
				event.copy = made.handle;
				if (!address || !deluge::modulation::postRecordEvent(event)) {
					// The render is excluded: write what it has queued, then this, so the writes land in order.
					deluge::modulation::applyRecordEvents(*lane.song);
					writeRecordedValue(*copy, event);
					deluge::modulation::noteWorkingCopyWritten(*copy);
#if ALPHA_OR_BETA_VERSION
					++(address ? deluge::modulation::recordRingFullFallbacks
					           : deluge::modulation::recordWritesWithoutAddress);
#endif
				}
				if (!doMPEMode) {
					play_.overriding = 1; // Latch - until we come to the next node
				}
				// Played now, before the render can move it on. Its base is the kernel's to write, after it has read
				// the old one for where the cleared stretch returns to.
				setPlayed(value);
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
				overrideFromNow(lane);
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
			actionLogger.recordUnautomatedParamChange(stack);
		}
	}

getOut:
	// The edit is the lane's new base, which save reads, and what it plays now; a recorded value is played already.
	// Resolved again: the automation delete commits the take, which may have moved the lane's store.
	if (!recorded) {
		setBase(*deluge::bridge::doc_of(lane), value);
		deluge::modulation::postLaneCommand(lane, {.kind = deluge::modulation::LaneCommand::Kind::BASE, .value = value},
		                                    0);
		// Played at the next block, as the render heard a manager's write; the snapshot brings the base at its
		// publish. Over the lane's nodes while playing, the value plays until the override ends, which no snapshot
		// holds
		// A new override taken here carries its time; otherwise the player keeps whatever override or latch it holds
		// (a TEMPORARY leaves it), as the cursor's carried it
		const bool overrides = isPlaying && !deluge::bridge::doc_of(lane)->nodes.empty() && overrideSince != 0;
		deluge::players::postPlayed(*lane.collection, lane.param_id,
		                            overrides ? deluge::players::PlayerCommand::Kind::OVERRIDE
		                                      : deluge::players::PlayerCommand::Kind::TEMPORARY,
		                            value, overrides ? overrideSince : 0);
	}
	bool automatedNow = recorded || isAutomated(*deluge::bridge::doc_of(lane));
	lane.collection->notifyParamModifiedInSomeWay(lane, {.before = oldValue,
	                                                     .after = value,
	                                                     .automation_changed = automationChanged,
	                                                     .automated_before = automatedBefore,
	                                                     .automated_now = automatedNow});
}

void AutoParam::writeRecordedValue(deluge::project::DocAutoParam& lane, const deluge::modulation::RecordEvent& event) {
	auto& nodesRef = lane.nodes;
	const int32_t livePos = event.livePos;
	const int32_t effectiveLength = event.effectiveLength;
	const bool reversed = event.reversed;
	const uint32_t timePerInternalTick = event.timePerInternalTick;

	// Since May 2020, we don't interpolate the start of the region if there was not another node just before it.
	// Perhaps in a perfect world, we'd also consider how different the new value is from the old value, and maybe even
	// insert a note to interpolate from.
	bool shouldInterpolateRegionStart = false;

	if (!reversed && std::ssize(nodesRef)) { // Yeah turns out we just don't need the result from this if we're
		// reversed. RIP the work I put into making this code reverse-compatible.
		// The old GREATER_OR_EQUAL/LESS comparison arg was literally an offset added to the lower bound
		int32_t prevNodeI = nodesRef.firstAtOrAfter(livePos + (int32_t)reversed) - (reversed ? 0 : 1);
		if (prevNodeI >= 0 && prevNodeI < std::ssize(nodesRef)) { // If there was a Node before livePos...
investigatePrevNode:
			ParamNode* prevNode = (ParamNode*)&nodesRef[prevNodeI];
			int32_t ticksAgo = livePos - prevNode->pos;
			if (reversed) {
				ticksAgo = -ticksAgo;
			}
			if (ticksAgo <= 0) {
				ticksAgo += effectiveLength;
			}
			shouldInterpolateRegionStart = (ticksAgo * timePerInternalTick < TIME_TO_INTERPOLATE_WITHIN);
		}
		else { // Or if there was no Node before livePos...

			int32_t timeSinceLoopPoint = livePos;
			if (reversed) {
				timeSinceLoopPoint = effectiveLength - timeSinceLoopPoint;
			}

			// If livePos was close enough to 0 that we need to look at wrapped Nodes back around on the right...
			if (timeSinceLoopPoint * timePerInternalTick < TIME_TO_INTERPOLATE_WITHIN) {
				prevNodeI = reversed ? 0 : (std::ssize(nodesRef) - 1);
				goto investigatePrevNode;
			}
		}
	}

	// The recordLiveValue kernel makes the node mutation: setNodeAtPos for the MPE / zero-clear shortcut, else
	// homogenizeRegion plus the reversed further-right-node fixup, then the base.
	if (!event.mpe && event.ticksToClear != 0) {
		freezeOnRejectedRegion(lane, livePos, event.ticksToClear, reversed, event.posAtWhichPlaybackWillCut);
	}
	int32_t leftI = deluge::project::recordLiveValue(
	    lane, livePos, event.value, event.ticksToClear, event.mpe, reversed || shouldInterpolateRegionStart,
	    effectiveLength, reversed, event.recordingLinearly, event.posAtWhichPlaybackWillCut);
	if (leftI == -1) {
		return;
	}

	// Now that we've definitely left any previous nodes alone, see if they form a linear run and we can delete some
	// of them?
	if (event.deleteLinearRun && std::ssize(nodesRef) >= 3) {
		int32_t prevI = leftI - 1;
		if (prevI == -1) {
			if (!event.backtrackingCouldLoopBack) {
				goto skipThat;
			}
			prevI = std::ssize(nodesRef) - 1;
		}
		deleteRedundantNodeInLinearRun(lane, prevI, effectiveLength, event.backtrackingCouldLoopBack);

skipThat: {}
	}

#if ENABLE_SEQUENTIALITY_TESTS
	nodesRef.testSequentiality("ffff");
#endif

#if ALPHA_OR_BETA_VERSION
	if (!nodesRef.empty()) {
		ParamNode* rightmostNode = &nodesRef[std::ssize(nodesRef) - 1];
		if (rightmostNode->pos >= effectiveLength) {
			FREEZE_WITH_ERROR("llll");
		}
	}
#endif
}

void AutoParam::projectScalarFromStore(const deluge::bridge::LaneTarget& lane, int32_t oldValue, bool isPlaying) {
	// The lane's store is read through the engine stack.
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithAutoParam const* modelStack = deluge::bridge::stack_of(lane, memory);
	// The store's current_value was already written model-first (ParamSnapshot::applyPatch); this derives the
	// engine's RT state from it, reproducing setCurrentValueInResponseToUserInput's non-recording scalar tail. A
	// scalar patch never touches nodes, so isAutomated is invariant across the write (automatedBefore ==
	// automatedNow) and the notify's automationChanged is false, matching the getOut: tail.
	auto& nodesRef = modelStack->doc()->nodes;
	stopInterpolating();
	// The playing-non-recording latch (the else-branch of the recording check): held until we hit some nodes.
	if (isPlaying && !nodesRef.empty()) {
		overrideFromNow(lane);
	}
	playBase(*modelStack->doc());
	const int32_t written = modelStack->doc()->current_value; // the base the patch wrote
	const bool overrides = isPlaying && !nodesRef.empty();
	deluge::players::postPlayed(
	    *lane.collection, lane.param_id,
	    overrides ? deluge::players::PlayerCommand::Kind::OVERRIDE : deluge::players::PlayerCommand::Kind::TEMPORARY,
	    written, overrides ? deluge::project::lane_play::override_stamp(AudioEngine::audioSampleTimer) : 0);
	bool automatedNow = isAutomated(*modelStack->doc());
	lane.collection->notifyParamModifiedInSomeWay(
	    lane, {.before = oldValue, .after = written, .automated_before = automatedNow, .automated_now = automatedNow});
}

void AutoParam::projectRegionFromStore(const deluge::bridge::LaneTarget& lane, int32_t oldValue, bool automatedBefore,
                                       deluge::project::RegionWriteResult result) {
	// The lane's store is read through the engine stack.
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithAutoParam const* modelStack = deluge::bridge::stack_of(lane, memory);
	// The store (nodes + current_value) was already written model-first (ParamSnapshot::applyPatch's region
	// kernel). Reproduce setValueForRegion's post-mutation tail from the branch
	// the kernel took (result.currentValueEffect). Playing the base is uniform: the value-taking
	// branches wrote the new value into the store; NotifyOnly left it unchanged.
	using deluge::project::RegionCurrentValueEffect;
	if (result.currentValueEffect == RegionCurrentValueEffect::SetAndResetInterp) {
		// clock-active, playhead inside the edited region: the engine resets the interpolation cursor here.
		stopInterpolating();
	}
	else if (result.currentValueEffect == RegionCurrentValueEffect::NotifyOnly) {
		// clock-active, playhead outside: the base did not change and the player plays the lane's automation on; only
		// the interface hears of it (the value it played once pushed the unchanged base to the player)
		view.notifyParamAutomationOccurred(modelStack->paramManager);
		playBase(*modelStack->doc()); // the cursor's write stays until a2c2b deletes it; nothing is posted
		const bool automatedNow = isAutomated(*modelStack->doc());
		lane.collection->notifyParamModifiedInSomeWay(lane, {.before = oldValue,
		                                                     .after = oldValue,
		                                                     .automation_changed = result.automationChanged,
		                                                     .automated_before = automatedBefore,
		                                                     .automated_now = automatedNow});
		return;
	}
	playBase(*modelStack->doc());
	const int32_t written = modelStack->doc()->current_value; // the base the region kernel wrote
	const bool keeps = result.currentValueEffect == RegionCurrentValueEffect::Set;
	// The base moved here, not by the snapshot: the player is told
	deluge::players::postPlayed(*lane.collection, lane.param_id, deluge::players::PlayerCommand::Kind::TEMPORARY,
	                            written, 0, keeps);
	bool automatedNow = isAutomated(*modelStack->doc());
	lane.collection->notifyParamModifiedInSomeWay(lane, {.before = oldValue,
	                                                     .after = written,
	                                                     .automation_changed = result.automationChanged,
	                                                     .automated_before = automatedBefore,
	                                                     .automated_now = automatedNow,
	                                                     .keeps_interpolation = keeps});
}

bool AutoParam::deleteRedundantNodeInLinearRun(deluge::project::DocAutoParam& doc, int32_t lastNodeInRunI,
                                               int32_t effectiveLength, bool mayLoopAroundBackToEnd) {
	return deluge::project::lane_play::delete_redundant_node_in_linear_run(doc, lastNodeInRunI, effectiveLength,
	                                                                       mayLoopAroundBackToEnd);
}

// action is optional. If you don't supply it, consequences won't be recorded
void AutoParam::deleteAutomation(Action* action, ModelStackWithAutoParam const* modelStack, bool shouldNotify) {
	if (modelStack->song != nullptr) {
		deluge::modulation::commitRecording(*modelStack->song); // nothing recorded lands after the delete
	}
	// Resolve the DOM node store via the ModelStack.
	auto& nodesRef = modelStack->doc()->nodes;

	bool wasAutomated = isAutomated(*modelStack->doc());
	const int32_t shownBefore = deluge::players::shownValue(*modelStack); // what showed, before the automation goes

	if (action) {
		action->recordParamChangeIfNotAlreadySnapshotted(modelStack, true);
	}

	else {
		nodesRef.clear();
	}
	if (!deluge::memory::onRenderTier()) {
		deluge::modulation::postLaneCommand(deluge::bridge::target_of(*modelStack, std::nullopt),
		                                    {.kind = deluge::modulation::LaneCommand::Kind::CLEAR}, 0);
	}

	stopInterpolating();
	cancelOverriding();
	if (!deluge::memory::onRenderTier()) {
		deluge::players::postPlayed(*modelStack->paramCollection, modelStack->paramId,
		                            deluge::players::PlayerCommand::Kind::CANCEL_OVERRIDES, 0);
	}

	if (shouldNotify && wasAutomated) {
		deluge::bridge::notify_modified(*modelStack, {.before = shownBefore,
		                                              .after = deluge::players::shownValue(*modelStack),
		                                              .automation_changed = true,
		                                              .automated_before = true,
		                                              .automated_now = false});
	}
}

// Beware. As this will do no notifying, the caller must ensure that any required notification is done.
// I.e. a ParamSet must be notified if automation is deleted.
void AutoParam::deleteAutomationBasicForSetup(deluge::project::DocAutoParam& doc) {
	doc.nodes.clear();
	resetInterpolationIncrement();
	play_.overriding = 0;
}

namespace {
/// @brief Run @p write, a write of the render's cursor state: as it is on the render, else with the render held off.
template <typename Write>
void writeCursor(Write write) {
	if (deluge::memory::onRenderTier()) {
		write();
		return;
	}
	AudioExcludedSection section;
	write();
}
} // namespace

void AutoParam::cancelOverriding() {
	writeCursor([&] { deluge::project::lane_play::cancel_override(play_); });
}

void AutoParam::overrideFromNow(const deluge::bridge::LaneTarget& lane) {
	// While recording, the latch drifts back on an overridden lane: it writes the lane's working copy
	if (playbackHandler.recording != RecordingMode::OFF && !deluge::memory::onRenderTier()) {
		(void)deluge::modulation::makeWorkingCopy(lane, deluge::modulation::kNodesPerRecordedWrite);
	}
	writeCursor([&] { deluge::project::lane_play::override_from(play_, AudioEngine::audioSampleTimer); });
}

void AutoParam::stopInterpolating() {
	writeCursor([&] { resetInterpolationIncrement(); });
}

/// Reverse the interpolation, now moving back toward the previous node.
void AutoParam::reverseInterpolationIncrement() {
	deluge::project::lane_play::reverse_interpolation(play_);
}

/// Whether the param interpolates in float (tempo): those that need more accuracy or have a small value range.
bool AutoParam::useFloatInterpolation(ModelStackWithAutoParam const* modelStack) {
	return modelStack->paramCollection->shouldInterpolateWithFloat(modelStack);
}

void AutoParam::setValuePossiblyForRegion(int32_t value, const deluge::bridge::LaneTarget& lane, int32_t pos,
                                          int32_t length, bool mayDeleteNodesInLinearRun) {
	if (length && lane.timeline != nullptr) {
		setValueForRegion(pos, length, value, lane);
	}
	else {
		setCurrentValueInResponseToUserInput(value, lane, true, -1, mayDeleteNodesInLinearRun);
	}
}

// For MPE when a note gets deleted, and we want to just simply delete nodes and let previous ones' value spill into
// this area.
void AutoParam::deleteNodesWithinRegion(ModelStackWithAutoParam const* modelStack, int32_t pos, int32_t length) {
	deluge::modulation::endTake(*modelStack->paramCollection); // no command the render makes to a working copy
	// The wiring (Action, whole-loop deleteAutomation, notify) stays here; only the partial region erase is
	// forwarded to the DOM kernel (with a value sync, since it may zero current_value when nothing remains).
	if (!isAutomated(*modelStack->doc())) {
		return;
	}
	const int32_t oldValue = deluge::players::shownValue(*modelStack); // what plays: the player's, where one plays it
	int32_t after = oldValue;                                          // the value the delete leaves
	int32_t effectiveLength = modelStack->getLoopLength();
	Action* action = actionLogger.getNewAction(ActionType::NOTE_EDIT, ActionAddition::ALLOWED);
	if (length >= effectiveLength) {
		deleteAutomation(action, modelStack); // whole loop — keep the engine's own snapshot/notify path
	}
	else {
		if (action) {
			action->recordParamChangeIfNotAlreadySnapshotted(modelStack, false);
		}
		deluge::project::DocAutoParam* doc = modelStack->doc();
		deluge::project::set_base(*doc, oldValue); // the value playing becomes the base
		deluge::project::deleteNodesWithinRegion(*doc, pos, length, effectiveLength);
		playBase(*doc);
		after = doc->current_value; // the base, or 0 where the delete emptied the lane (the kernel's MPE safety)
	}
	// The whole loop's automation went (the value is unchanged), or the value playing became the base
	deluge::bridge::notify_modified(*modelStack, {.before = oldValue,
	                                              .after = after,
	                                              .automation_changed = true,
	                                              .automated_before = true,
	                                              .automated_now = isAutomated(*modelStack->doc())});
}

int32_t AutoParam::setNodeAtPos(deluge::project::DocAutoParam& doc, int32_t pos, int32_t value,
                                bool shouldInterpolate) {
	// Forward the node mutation to the DOM kernel. The kernel is infallible on this container (index-based insert),
	// so it never returns -1.
	return deluge::project::setNodeAtPos(doc, pos, value, shouldInterpolate);
}

void AutoParam::setValueForRegion(uint32_t pos, uint32_t length, int32_t value, const deluge::bridge::LaneTarget& lane,
                                  ActionType actionType) {
	deluge::modulation::endTake(*lane.collection); // no command the render makes to a working copy
	// The undo log and the automation delete take an engine stack.
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithAutoParam* stack = deluge::bridge::stack_of(lane, memory);
	deluge::project::DocAutoParam& doc = *deluge::bridge::doc_of(lane);
	auto& nodesRef = doc.nodes;

	const int32_t oldValue = deluge::players::shownValue(*stack); // what plays: the player's, where one plays it
	bool automatedBefore = isAutomated(doc);
	bool automationChanged = false;

	int32_t after = oldValue; // the value the write leaves (the base it takes, where it takes one)
	bool keeps = false;       // whether that value carries on interpolating

	int32_t firstI, mostRecentI;

	int32_t effectiveLength = deluge::bridge::lane_timing(lane).loop_length;

	// If the user is holding down a pad for an extended NoteRow, which is beyond the length of the Clip, and they're
	// trying to edit this Param for the Clip, well that can't happen because they're then trying to edit beyond the
	// length that this automation may exist within.
	if (pos >= effectiveLength) {
		return;
	}

	Action* action = actionLogger.getNewAction(actionType, ActionAddition::ALLOWED);

	if (action) {
		action->recordParamChangeIfNotAlreadySnapshotted(stack);
	}

	// First, special case if our region covers the whole NoteRow / Clip / TimelineCounter
	if (length == effectiveLength) {
		if (isAutomated(doc)) {
			deleteAutomation(action, stack);
		}
		else {
			if (action) {
				action->recordParamChangeIfNotAlreadySnapshotted(stack, false);
			}
		}
		setBase(*deluge::bridge::doc_of(lane), value);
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

		// automation interpolation
		// when this feature is enabled, interpolation is enforced on manual automation editing in the automation
		// instrument clip view

		const bool clockActive = playbackHandler.isEitherClockActive();
		bool inRegionNow = false;
		{
			// The region's first index is compared with the playhead's below: one section, so a render-side record
			// write cannot move the nodes between them.
			AudioExcludedSection section;
			if (getRootUI() == &automationView) {
				firstI = homogenizeRegion(lane, pos, length, value, automationView.interpolationBefore,
				                          automationView.interpolationAfter, effectiveLength, false);
			}
			else {
				firstI = homogenizeRegion(lane, pos, length, value, false, false, effectiveLength, false);
			}

			if (firstI == -1) {
				return;
			}

			if (clockActive) {
				// If we're in the region right now...
				// Read inside the section: the live position moves with the render.
				const deluge::bridge::LaneTiming timing = deluge::bridge::lane_timing(lane);
				mostRecentI = nodesRef.firstAtOrAfter(timing.live_pos + !timing.reversed) - 1;
				if (mostRecentI == -1) {
					mostRecentI = std::ssize(nodesRef) - 1;
				}
				inRegionNow = mostRecentI == firstI;
			}
		}

		automationChanged = true;

		if (!clockActive || inRegionNow) {
			if (clockActive) {
				stopInterpolating();
			}
			setBase(*deluge::bridge::doc_of(lane), value);
			after = value;
			keeps = !clockActive;
		}
		else {
			view.notifyParamAutomationOccurred(lane.manager);
		}
	}

	// Resolved again: the automation delete commits the take, which may have moved the lane's store.
	// The base taken (the playhead outside an edited region leaves it, and the player its automation: nothing posted)
	lane.collection->notifyParamModifiedInSomeWay(lane, {.before = oldValue,
	                                                     .after = after,
	                                                     .automation_changed = automationChanged,
	                                                     .automated_before = automatedBefore,
	                                                     .automated_now = isAutomated(*deluge::bridge::doc_of(lane)),
	                                                     .keeps_interpolation = keeps});
}

#define REGION_EDGE_LEFT 0
#define REGION_EDGE_RIGHT 1

// Returns index of leftmost node of region, or -1 if error
int32_t AutoParam::homogenizeRegion(const deluge::bridge::LaneTarget& lane, int32_t startPos, int32_t length,
                                    int32_t startValue, bool interpolateLeftNode, bool interpolateRightNode,
                                    int32_t effectiveLength, bool reversed, int32_t posAtWhichClipWillCut) {
	// Forward to the DOM kernel. recordingLinearly is a Clip's: the song as a timeline is not one, and never reaches
	// the forward-wrap branch that reads the flag (its effectiveLength is 2147483647), so false is right there.
	bool recordingLinearly = false;
	if (lane.timeline != nullptr && lane.timeline != static_cast<TimelineCounter*>(lane.song)) {
		recordingLinearly = static_cast<Clip*>(lane.timeline)->getCurrentlyRecordingLinearly();
	}
	deluge::project::DocAutoParam& doc = *deluge::bridge::doc_of(lane);
	freezeOnRejectedRegion(doc, startPos, length, reversed, posAtWhichClipWillCut);
	return deluge::project::homogenizeRegion(doc, startPos, length, startValue, interpolateLeftNode,
	                                         interpolateRightNode, effectiveLength, reversed, recordingLinearly,
	                                         posAtWhichClipWillCut);
}

// The reason for specifying whether we're reversing is that at the exact pos of a non-interpolating node, where the
// value abruptly changes, well whether we want the value to the left or the right depends on which direction we're
// going.
int32_t AutoParam::getValueAtPos(uint32_t pos, ModelStackWithAutoParam const* modelStack, bool reversed) {
	// Forward to the DOM read kernel. getLoopLength() is safe to fetch eagerly (a length, not a null-deref;
	// processCurrentPos already reads it unconditionally). The kernel special-cases the infinite length
	// (2147483647).
	return deluge::project::getValueAtPos(modelStack->laneView(), pos, modelStack->getLoopLength(), reversed);
}

void AutoParam::grabValueFromPos(uint32_t pos, ModelStackWithAutoParam const* modelStack, int32_t before) {
	deluge::playback::notePositionWrite();
	const deluge::project::LaneView lane = modelStack->laneView();
	(void)deluge::project::lane_play::grab(lane, play_, static_cast<int32_t>(pos), modelStack->getLoopLength());
	if (deluge::players::Binding* binding = modelStack->paramCollection->binding()) {
		binding->grabbed(*modelStack->paramCollection, modelStack->paramId, static_cast<int32_t>(pos),
		                 modelStack->getLoopLength());
	}
	else {
		modelStack->paramCollection->notePositioned(static_cast<int32_t>(pos), modelStack->getLoopLength(), false);
	}
	// The grab's value, from the lane (from what played before, not the cursor)
	deluge::project::lane_play::PlayState grabbed{.value = before};
	if (deluge::project::lane_play::grab(lane, grabbed, static_cast<int32_t>(pos), modelStack->getLoopLength())) {
		// A grab leaves the interpolation as it is (the kernel's contract): the player's slope carries on
		deluge::bridge::notify_modified(*modelStack, {.before = before,
		                                              .after = grabbed.value,
		                                              .automation_changed = false,
		                                              .automated_before = true,
		                                              .automated_now = true,
		                                              .keeps_interpolation = true});
	}
}

void AutoParam::setPlayPos(uint32_t pos, ModelStackWithAutoParam const* modelStack, bool reversed) {
	deluge::playback::notePositionWrite();
	const deluge::project::LaneView lane = modelStack->laneView();
	const int32_t before = deluge::players::shownValue(*modelStack); // what played, before the player is told
	const deluge::project::lane_play::Context where{
	    .pos = static_cast<int32_t>(pos),
	    .length = lane.empty() ? 0 : modelStack->getLoopLength(),
	    .reversed = reversed,
	    .float_interpolation = !lane.empty() && useFloatInterpolation(modelStack),
	    .now = AudioEngine::audioSampleTimer,
	};
	// The seek's value and slope, from the lane alone (a seek derives both from it: nothing prior is read)
	deluge::project::lane_play::PlayState sought{};
	const bool moved = deluge::project::lane_play::seek(lane, sought, where);
	if (moved) {
		play_ = sought; // a lane with no nodes keeps its value
	}
	// The player plays from where the playhead now is, as the manager does
	if (deluge::players::Binding* binding = modelStack->paramCollection->binding()) {
		binding->sought(*modelStack->paramCollection, modelStack->paramId, where);
	}
	else if (moved) {
		modelStack->paramCollection->notePositioned(static_cast<int32_t>(pos), modelStack->getLoopLength(), reversed);
	}
	if (moved) {
		deluge::bridge::notify_modified(*modelStack, {.before = before,
		                                              .after = sought.value,
		                                              .automation_changed = false,
		                                              .automated_before = true,
		                                              .automated_now = true,
		                                              .keeps_interpolation = sought.interpolating()});
	}
}

void AutoParam::flattenReverse(deluge::project::DocAutoParam& doc, int32_t reverseDirectionWithLength) {
	deluge::project::flattenReverse(doc, reverseDirectionWithLength); // forwards to the DOM kernel
}

// Wait, surely this should be undoable?
void AutoParam::generateRepeats(deluge::project::DocAutoParam& doc, uint32_t oldLength, uint32_t newLength,
                                bool shouldPingpong) {
	deluge::project::generateRepeats(doc, oldLength, newLength, shouldPingpong); // forwards to the DOM kernel
}

void AutoParam::appendParam(deluge::project::DocAutoParam& doc, deluge::project::DocAutoParam const& srcDoc,
                            int32_t oldLength, int32_t reverseThisRepeatWithLength, bool pingpongingGenerally) {
	// Forward to the DOM kernel; the source param's nodes come from its DocAutoParam handle.
	deluge::project::appendParam(doc, srcDoc, oldLength, reverseThisRepeatWithLength, pingpongingGenerally);
}

void AutoParam::trimToLength(uint32_t newLength, Action* action, ModelStackWithAutoParam const* modelStack) {
	// Resolve the DOM node store via the ModelStack.
	auto& nodesRef = modelStack->doc()->nodes;

	// If no nodes, nothing to do
	if (nodesRef.empty()) {
		return;
	}

	// If final node is within new length, also nothing to do
	ParamNode* lastNode = nodesRef.tryGetLast();
	if (lastNode) { // Should always be one...
		if (lastNode->pos < newLength) {
			return;
		}
	}

	// The trim, the snapshot swap and the node at 0 are one section: the render never sees the nodes stolen but not
	// replaced, or a node at 0 not yet placed.
	deluge::project::EditGuard guard{deluge::project::ModelEdit::NODE_KERNEL};

	// To ensure that the effective value at pos 0 remains the same even after earlier nodes deleted, we might need to
	// add a new, non-interpolating node there.
	bool needNewNodeAt0 = nodesRef.tryGet(0)->pos; // Deactivated for now, but I'm going to enable in the ModelStacks
	                                               // branch, where we have a TimelineCounter here.
	int32_t oldValueAt0;
	if (needNewNodeAt0) {
		oldValueAt0 = getValueAtPos(0, modelStack);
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
					ParamNode* newNode = &nodesRef[0];
					newNode->pos = 0;
					newNode->value = oldValueAt0;
					newNode->interpolated = false;
				}
			}
		}

		// Or if action...
		else {

			// If action already has a backed up snapshot for this param, can still just do a basic trim
			const std::optional<deluge::project::ParamAddress> address = deluge::edits::addressFor(*modelStack);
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
					ParamNode* __restrict__ sourceNode = &nodesRef[i];
					ParamNode* __restrict__ destNode = &newNodes[i];

					*destNode = *sourceNode;
				}

				// We've kept the original Nodes separate in memory, so can steal them into an undo-accessible snapshot
				action->recordParamChangeDefinitely(modelStack, true); // Steal

				// And, need to swap the new Nodes in
				nodesRef.swap(newNodes);

				goto addNewNodeAt0IfNecessary;
			}
		}
	}

	// Or if no nodes afterwards
	else {
		if (action) {
			action->recordParamChangeIfNotAlreadySnapshotted(modelStack, true); // Steal
		}
		nodesRef.clear();    // Delete them - either if no action, or if the above chose not to steal them.
		stopInterpolating(); // In case we were interpolating.
	}
}

void AutoParam::writeToFile(deluge::project::DocAutoParam const& doc, Serializer& writer, bool writeAutomation,
                            int32_t value, int32_t* valueForOverride) {
	char buffer[9];

	writer.write("0x");

	int32_t valueNow = (valueForOverride && isAutomated(doc)) ? *valueForOverride : value;

	intToHex(valueNow, buffer);
	writer.write(buffer);

	if (writeAutomation) {

		for (int32_t i = 0; i < std::ssize(doc.nodes); i++) {
			const ParamNode* thisNode = &doc.nodes[i];
			intToHex(thisNode->value, buffer);
			writer.write(buffer);

			uint32_t pos = thisNode->pos;
			if (thisNode->interpolated) {
				pos |= ((uint32_t)1 << 31);
			}
			intToHex(pos, buffer);
			writer.write(buffer);
		}
	}
}

// Returns error code.
// If you're gonna call this, you probably need to tell the ParamSet that this Param has automation now, if it does.
// Or, to make things easier, you should just call the ParamSet instead, if possible.
Error AutoParam::readFromFile(deluge::project::DocAutoParam& doc, Deserializer& reader, int32_t readAutomationUpToPos) {

	// Must first delete any automation because sometimes, due to that annoying support I have to do for late-2016
	// files, we'll be overwriting a cloned ParamManager, which might have had automation.
	deleteAutomationBasicForSetup(doc);

	// The value as the model reads it; its nodes then join this lane's store in order. The text and the lane come
	// from the heap, which throws when it is full.
	try {
		std::string text;
		if (reader.readTagOrAttributeValueString(text) != Error::NONE) {
			return Error::NONE;
		}
		const auto read = deluge::project::decode_automation(text, readAutomationUpToPos);
		if (!read) {
			return read.error() == deluge::project::AutomationError::OUT_OF_MEMORY ? Error::INSUFFICIENT_RAM
			                                                                       : Error::NONE;
		}
		setBase(doc, read->current_value);
		(void)doc.nodes.reserveExtra(static_cast<int32_t>(read->nodes.size())); // a failure shows at the insert
		for (const ParamNode& node : read->nodes) {
			const int32_t i = doc.nodes.insertSorted(node.pos, true).value_or(-1);
			if (i == -1) {
				return Error::INSUFFICIENT_RAM;
			}
			doc.nodes[i] = node;
		}
	} catch (deluge::exception&) {
		return Error::INSUFFICIENT_RAM;
	}
	return Error::NONE;
}

bool AutoParam::containedSomethingBefore(bool wasAutomatedBefore, uint32_t valueBefore, uint32_t neutralValue) {
	return (wasAutomatedBefore || valueBefore != neutralValue);
}

// The kernel works on the lane's base. The legacy instrument runs it on what the param plays now, so the played value
// becomes the base first, and the result is played.
void AutoParam::shiftValues(deluge::project::DocAutoParam& doc, int32_t offset, int32_t played) {
	deluge::project::set_base(doc, played);
	deluge::project::shiftValues(doc, offset);
	playBase(doc);
}

void AutoParam::shiftHorizontally(deluge::project::DocAutoParam& doc, int32_t amount, int32_t effectiveLength) {
	deluge::project::shiftHorizontally(doc, amount, effectiveLength); // forwards to the DOM kernel
}

void AutoParam::swapState(AutoParamState* state, const deluge::bridge::LaneTarget& lane) {
	// The lane's store is read through the engine stack.
	alignas(ModelStackWithAutoParam) char memory[MODEL_STACK_MAX_SIZE];
	ModelStackWithAutoParam const* modelStack = deluge::bridge::stack_of(lane, memory);
	deluge::modulation::endTake(*modelStack->paramCollection); // no command the render makes to a working copy
	// Resolve the DOM node store via the ModelStack.
	auto& nodesRef = modelStack->doc()->nodes;
	bool automatedBefore = isAutomated(*modelStack->doc());

	// What plays now (the player's, where one plays the lane): the value a redo puts back, and the change's old value
	const int32_t oldValueHere = deluge::players::shownValue(*modelStack);
	const int32_t restoredValue = state->value; // the value the undo (or redo) puts back
	play_.value = state->value;
	state->value = oldValueHere;
	const int32_t oldBase = modelStack->doc()->current_value;
	deluge::project::set_base(*modelStack->doc(), state->base);
	state->base = oldBase;
	nodesRef.swap(state->nodes);

	bool automatedNow = isAutomated(*modelStack->doc());

	// The restored value: what the player playing the set plays now; a set no player plays has no transient state, so
	// what it shows once restored (P5-4a2c2a). It plays from now, its interpolation stopped.
	const int32_t restored =
	    lane.collection->binding() != nullptr ? restoredValue : deluge::players::shownValue(*modelStack);
	lane.collection->notifyParamModifiedInSomeWay(lane, {.before = oldValueHere,
	                                                     .after = restored,
	                                                     .automation_changed = true,
	                                                     .automated_before = automatedBefore,
	                                                     .automated_now = automatedNow});
}

void AutoParam::paste(int32_t startPos, int32_t endPos, float scaleFactor, ModelStackWithAutoParam const* modelStack,
                      CopiedParamAutomation* copiedParamAutomation, bool isPatchCable) {
	// Resolve the DOM node store via the ModelStack.
	auto& nodesRef = modelStack->doc()->nodes;

	bool automatedBefore = isAutomated(*modelStack->doc());
	const int32_t shownBefore = deluge::players::shownValue(*modelStack); // what showed, before the nodes land
	int32_t effectiveLength = modelStack->getLoopLength();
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
		int32_t startValue = getValueAtPos(startPos, modelStack);
		int32_t endValue = getValueAtPos(wrappedEndPos, modelStack);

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
				ParamNode* resetNode = nodesRef.tryGet(resetI);

				if (resetNode == nullptr || resetNode->pos != resetPos) {
					bool previousNodeInterpolated = resetNode != nullptr ? resetNode->interpolated : true;
					auto error = deluge::error_of(nodesRef.insertAt(resetI));
					if (error != Error::NONE) {
						return;
					}

					resetNode = &nodesRef[resetI];
					resetNode->pos = resetPos;
					resetNode->interpolated = previousNodeInterpolated;
				}

				resetNode->value = startValue;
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
				ParamNode* resetNode = nodesRef.tryGet(resetI);

				if (!resetNode || resetNode->pos != resetPos) {
					auto error = deluge::error_of(nodesRef.insertAt(resetI));
					if (error != Error::NONE) {
						return;
					}

					resetNode = &nodesRef[resetI];
					resetNode->pos = resetPos;
					resetNode->interpolated = finalNode.interpolated;
				}

				resetNode->value = endValue;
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
			ParamNode* nodeDest = nodesRef.tryGet(nodeDestI);
			if (!nodeDest) {
				return;
			}

			nodeDest->value = nodeSource->value;
			nodeDest->interpolated = nodeSource->interpolated;

			if (isPatchCable) {
				nodeDest->value >>= 1;
			}

			minPos = newPos + 1;
		}
	}

	// TODO: should play_.value instantly change if we're playing?

	nodesRef.testSequentiality("E440");

	deluge::bridge::notify_modified(*modelStack,
	                                deluge::model::LaneChange{.before = shownBefore,
	                                                          .after = deluge::players::shownValue(*modelStack),
	                                                          .automation_changed = true,
	                                                          .automated_before = automatedBefore,
	                                                          .automated_now = isAutomated(*modelStack->doc())});
}

void AutoParam::copy(int32_t startPos, int32_t endPos, CopiedParamAutomation* copiedParamAutomation, bool isPatchCable,
                     ModelStackWithAutoParam const* modelStack) {
	// Resolve the DOM node store via the ModelStack.
	auto& nodesRef = modelStack->doc()->nodes;

	// And if any of them are in the right zone...
	int32_t startI = nodesRef.firstAtOrAfter(startPos);
	int32_t endI = nodesRef.firstAtOrAfter(endPos);

	copiedParamAutomation->width = endPos - startPos;

	copiedParamAutomation->numNodes = endI - startI;

	bool insertingExtraNodeAtStart = false;

	if (copiedParamAutomation->numNodes) {
		ParamNode* firstNode = &nodesRef[startI];
		if (firstNode->pos != startPos) {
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
			newNode->value = getValueAtPos(startPos, modelStack);
			newNode->interpolated = false;

			if (isPatchCable) {
				newNode->value = cable_node_value(newNode->value);
			}

			n++;
		}

		// Fill in all the Nodes' details
		int32_t readingNodeI = startI;

		for (; n < copiedParamAutomation->numNodes; n++) {
			ParamNode* nodeToCopy = &nodesRef[readingNodeI];
			ParamNode* newNode = &copiedParamAutomation->nodes[n];

			*newNode = *nodeToCopy;
			newNode->pos -= startPos;

			if (isPatchCable) {
				newNode->value = cable_node_value(newNode->value);
			}

			readingNodeI++;
		}
	}
}

// For MIDI CCs, which prior to V2.0 did interpolation.
// And MIDI pitch bend, which prior to V3.2 did interpolation.
// Returns error code.
// quantizationRShift would be 25 for 7-bit CC values (cos 32 - 25 == 7).
// Or it'd ideally be 18 for 14-bit pitch bend data, but that'd be a bit overkill.
Error AutoParam::makeInterpolationGoodAgain(deluge::project::DocAutoParam& doc, int32_t clipLength,
                                            int32_t quantizationRShift) {
	// Forward to the DOM kernel; it returns false only on the INSUFFICIENT_RAM path.
	return deluge::project::makeInterpolationGoodAgain(doc, clipLength, quantizationRShift) ? Error::NONE
	                                                                                        : Error::INSUFFICIENT_RAM;
}

void AutoParam::transposeCCValuesToChannelPressureValues(deluge::project::DocAutoParam& doc) {
	deluge::project::transposeCCValuesToChannelPressure(doc); // just read: the base is what the file held
	playBase(doc);
}

/// this is used in arranger view to delete time between automation nodes (shift + <>)
void AutoParam::deleteTime(int32_t startPos, int32_t lengthToDelete, ModelStackWithAutoParam* modelStack) {
	// Forward to the DOM kernel (the revertability Action is handled by the caller).
	deluge::project::deleteTime(*modelStack->doc(), startPos, lengthToDelete, modelStack->getLoopLength());
}

/// this is used in arranger view to insert time between automation nodes (shift + <>)
void AutoParam::insertTime(deluge::project::DocAutoParam& doc, int32_t pos, int32_t lengthToInsert) {
	deluge::project::insertTime(doc, pos, lengthToInsert); // forwards to the DOM kernel
}

// Offset must be either 1 or -1.
void AutoParam::moveRegionHorizontally(ModelStackWithAutoParam const* modelStack, int32_t pos, int32_t length,
                                       int32_t offset, int32_t lengthBeforeLoop, Action* action) {
	deluge::modulation::endTake(*modelStack->paramCollection); // no command the render makes to a working copy
	// The Action-snapshot wiring stays here; the node mutation is forwarded to the DOM kernel. The empty-gate stays
	// here so we don't snapshot an Action when there's nothing to move.
	if (modelStack->doc()->nodes.empty()) {
		return;
	}
	if (action) {
		action->recordParamChangeDefinitely(modelStack, false);
	}
	deluge::project::moveRegionHorizontally(*modelStack->doc(), pos, length, offset, lengthBeforeLoop);
}

void AutoParam::nudgeNonInterpolatingNodesAtPos(int32_t pos, int32_t offset, int32_t lengthBeforeLoop, Action* action,
                                                ModelStackWithAutoParam const* modelStack) {
	// The Action snapshot fires whenever a node exists at pos, regardless of whether the node is interpolated;
	// forward the node mutation to the DOM kernel, then reset the RT interpolation.
	if (action && modelStack->doc()->nodes.find_key(pos) != modelStack->doc()->nodes.end()) {
		action->recordParamChangeDefinitely(modelStack, false);
	}
	deluge::project::nudgeNonInterpolatingNodesAtPos(*modelStack->doc(), pos, offset, lengthBeforeLoop);
	if (modelStack->doc()->nodes.empty()) {
		stopInterpolating(); // In case we were interpolating.
	}
}

void AutoParam::notifyPingpongOccurred() {
	reverseInterpolationIncrement();
}

void AutoParam::stealNodes(ModelStackWithAutoParam const* modelStack, int32_t pos, int32_t regionLength,
                           int32_t loopLength, Action* action, StolenParamNodes* stolenNodeRecord) {
	deluge::modulation::endTake(*modelStack->paramCollection); // no command the render makes to a working copy
	// Resolve the DOM node store via the ModelStack.
	auto& nodesRef = modelStack->doc()->nodes;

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
				action->recordParamChangeIfNotAlreadySnapshotted(modelStack);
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
					memcpy(&stolenNodes[destI], &nodesRef[sourceI], sizeof(ParamNode));
					// stolenNodes[destI] = *(ParamNode*)&nodes[sourceI];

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

void AutoParam::insertStolenNodes(ModelStackWithAutoParam const* modelStack, int32_t pos, int32_t regionLength,
                                  int32_t loopLength, Action* action, StolenParamNodes* stolenNodeRecord) {
	deluge::modulation::endTake(*modelStack->paramCollection); // no command the render makes to a working copy
	// Resolve the DOM node store via the ModelStack.
	auto& nodesRef = modelStack->doc()->nodes;

	bool wasAutomatedBefore = isAutomated(*modelStack->doc());
	const int32_t shownBefore = deluge::players::shownValue(*modelStack); // what showed, before the nodes land

	if (action) {
		action->recordParamChangeIfNotAlreadySnapshotted(modelStack);
	}

	{
		// The clear and each node's insert and copy are one section: a copied node holds its stolen pos until it is
		// set.
		deluge::project::EditGuard guard{deluge::project::ModelEdit::NODE_KERNEL};
		// First, clear the area
		stealNodes(modelStack, pos, regionLength, loopLength, action);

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
			ParamNode* destNode = (ParamNode*)&nodesRef[destI];

			memcpy(destNode, stolenNode, sizeof(ParamNode));
			//*destNode = *stolenNode;
			destNode->pos = destPos;
		}
	}

	deluge::bridge::notify_modified(*modelStack,
	                                deluge::model::LaneChange{.before = shownBefore,
	                                                          .after = deluge::players::shownValue(*modelStack),
	                                                          .automation_changed = true,
	                                                          .automated_before = wasAutomatedBefore,
	                                                          .automated_now = isAutomated(*modelStack->doc())});

	nodesRef.testSequentiality("E423");
}

// Disregards a node that's right at pos.
// Maybe I ought to make this take cut-points into consideration... but I can't see a need yet...
int32_t AutoParam::getDistanceToNextNode(ModelStackWithAutoParam const* modelStack, int32_t pos, bool reversed) {
	// Forward to the DOM read kernel, supplying the timeline context (loop length) it takes explicitly.
	return deluge::project::getDistanceToNextNode(*modelStack->doc(), pos, modelStack->getLoopLength(), reversed);
}

/*
    for (int32_t i = 0; i < std::ssize(nodes); i++) {
        ParamNode* thisNode = &nodes[i];

    }
 */
