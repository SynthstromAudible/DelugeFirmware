#include "model/edits/set_param_value.h"
#include "base/error.h"
#include "definitions.h"
#include "definitions_cxx.hpp"
#include "instruments/classic/params.h"
#include "model/edits/edit.h"
#include "model/edits/edit_cable.h"

#include "host/chains/params.h"
#include "instruments/classic/cables.h"
#include "io/debug/log.h"
#include "model/action/action.h" // recordParamChangeIfNotAlreadySnapshotted (region undo snapshot)
#include "model/action/action_logger.h"
#include "model/clip/clip.h" // Clip::getCurrentlyRecordingLinearly (region context)
#include "model/instrument/kit.h"
#include "model/model_stack.h"
#include "model/project_bridge/lane_target.h"
#include "model/project_bridge/owner_plugin.h"
#include "model/project_bridge/param_selection.h"
#include "model/project_bridge/param_stack.h"
#include "model/snapshot/param_snapshot.h" // ParamSnapshot::applyPatch
#include "model/song/song.h"               // engine Song (tc != song comparison)
#include "model/timeline_counter.h"
#include "modulation/action/action_type.h"
#include "modulation/automation/auto_param.h"
#include "modulation/automation/lane_command.h"
#include "modulation/automation/lane_ops.h"
#include "modulation/automation/record_events.h"
#include "modulation/params/param.h"
#include "modulation/patch/patch_cable_set.h"
#include "playback/playback_handler.h"
#include "plugin/types/param.h"
#include "processing/engines/audio_engine.h"
#include "processing/players/playing_value.h"
#include "project/interpolation.h"
#include "project/owner_plugin.h"
#include "project/param_address.h"
#include "project/param_automation.h" // DocAutoParam::nodes
#include "project/param_edit.h"
#include "project/song.h" // Song::resolveParam
#include <cstdint>
#include <optional>

namespace deluge::edits {

namespace {
/// The value @p lane plays now: its player's where one plays it, else its manager's.
int32_t playingNow(const bridge::LaneTarget& lane) {
	return players::shownValue(lane);
}
} // namespace

namespace {
// Gather the timeline/playback context the region patch needs, reading it from the borrowed engine stack at exactly
// the sites AutoParam::setValueForRegion / homogenizeRegion read it, so applyPatch's region path matches the engine's
// in-line setter. The interpolation is the write's own.
// livePos/reversed are consulted by the kernel only when the clock is active (auto_param.cpp routes to
// yesChangeCurrentValue otherwise), so they are gathered lazily and stay safe on a stopped-transport stack.
deluge::snapshot::RegionContext gatherRegionContext(const deluge::bridge::LaneTarget& lane,
                                                    project::Interpolation interpolation, bool hold) {
	const deluge::bridge::LaneTiming timing = deluge::bridge::lane_timing(lane);
	deluge::snapshot::RegionContext r{.hold = hold};
	r.effectiveLength = timing.loop_length;
	r.interpolation = interpolation;
	r.recordingLinearly = timing.recording_linearly;
	r.clockActive = playbackHandler.isEitherClockActive();
	if (r.clockActive) {
		r.livePos = timing.live_pos;
		r.currentlyPlayingReversed = timing.reversed;
	}
	return r;
}
} // namespace

/// Whether the reverb's sidechain copies the param @p lane names: any owner's sidechain shape, the song's or a global
/// effectable's sidechain volume, or a sound's cable from the sidechain to its reverb send.
bool copiedByReverbSidechain(const bridge::LaneTarget& lane) {
	namespace classic = deluge::instruments::classic;
	namespace chains = deluge::host::chains;
	const std::optional<project::PluginParam> param = bridge::pluginParamOf(lane.kind, lane.param_id);
	if (!param || param->target.space != project::ParamSpace::ENGINE) {
		return false;
	}
	const plugin::ParamId id = param->target.id;
	if (param->plugin == bridge::OwnerPlugin::GLOBAL_EFFECTABLE) {
		return id == chains::param::kCompressorShape || id == chains::param::kSidechainCompressorVolume;
	}
	if (const std::optional<classic::CableRoute> route = classic::cable_route(id)) {
		return route->source == PatchSource::Sidechain && route->destination == classic::param::kVolumePostReverbSend;
	}
	return id == classic::param::kCompressorShape;
}

/// Mark the instrument that owns @p address edited: an INSTRUMENT owner, or the kit holding a DRUM owner.
void mark_owner_edited(::Song& song, const project::ParamAddress& address) {
	using Kind = project::OwnerId::Kind;
	for (Output* output = song.live.media.first_output; output != nullptr; output = output->next) {
		const bool owns = address.owner.kind == Kind::INSTRUMENT
		                      ? output->id() == address.owner.id
		                      : address.owner.kind == Kind::DRUM && output->type == OutputType::KIT
		                            && static_cast<Kit*>(output)->drumWithId(address.owner.id) != nullptr;
		if (owns) {
			if (output->type != OutputType::AUDIO) {
				static_cast<Instrument*>(output)->beenEdited();
			}
			return;
		}
	}
}

std::optional<bridge::LaneTarget> lane_for(::Song& song, project::ParamAddress& address,
                                           SetParamValue::Resolve resolve) {
	switch (resolve) {
	case SetParamValue::Resolve::READ:
		return bridge::lane_at(song, address);
	case SetParamValue::Resolve::WRITE:
	case SetParamValue::Resolve::LEARNED:
		return bridge::lane_for_write(song, address);
	case SetParamValue::Resolve::EXACT:
		return bridge::lane_exact(song, address);
	}
	return std::nullopt;
}

Error SetParamValue::apply(Context& ctx) {
	const std::optional<bridge::LaneTarget> lane =
	    lane_for(ctx.song, address_, write_ == Write::SETUP ? Resolve::EXACT : resolve_);
	if (!lane) {
		return Error::UNSPECIFIED;
	}
	if (write_ == Write::SETUP) {
		automation::set_current_value_no_reversion(*lane, newValue_);
		return Error::NONE;
	}
	const Error error = write(ctx, *lane);
	if (error == Error::NONE && copiedByReverbSidechain(*lane)) {
		AudioEngine::mustUpdateReverbParamsBeforeNextRender = true;
	}
	// A learned knob's write marks nothing edited: only a gold knob's does.
	if (error == Error::NONE && resolve_ == Resolve::WRITE) {
		mark_owner_edited(ctx.song, address_);
	}
	return error;
}

Error SetParamValue::write(Context& ctx, const bridge::LaneTarget& lane) {
	// The Edit owns its undo record: snapshot the before-state into the open Action up front, replicating the guard
	// at the interior log site (auto_param.cpp setCurrentValueInResponseToUserInput, "record value change")
	// evaluated pre-mutation. The interior log then dedupes via Action::containsConsequenceParamChange, so this
	// pre-log is idempotent (other callers still rely on the interior log).
	//
	// The interior log fires iff execution reaches its site AND (nodes.empty() || !isPlaying) AND
	// value != currentValue. It is reached on the SCALAR path only (a nonzero-length region edit goes to
	// setValueForRegion, which manages its own Action). The recording-armed branch never yields an
	// unautomated-value-change Action — it either early-exits (shift-delete / clip-too-short) or falls through with
	// nodes now non-empty — so excluding every (isPlaying && recordingArmed) case matches it exactly.
	// setValuePossiblyForRegion sends (length != 0 && timelineCounterIsSet) to setValueForRegion; everything else is
	// the scalar path that reaches the interior unautomated-change log.
	const bool scalarPath = length_ == 0 || lane.timeline == nullptr;

	// Hoisted out of the pre-log so the model-first decision below can reuse them. recordingActive is the exact
	// condition under which the scalar poke RECORDS automation (setCurrentValueInResponseToUserInput's recording
	// branch) — that case is not model-first (it writes nodes); everything else is the plain scalar tail.
	bool isPlaying = false;
	bool recordingActive = false;
	if (scalarPath) {
		isPlaying = playbackHandler.isEitherClockActive() && !playbackHandler.ticksLeftInCountIn
		            && (lane.timeline == nullptr || lane.timeline->isPlayingAutomationNow());
		const bool recordingArmed = playbackHandler.recording != RecordingMode::OFF && lane.timeline != nullptr
		                            && lane.timeline->armedForRecording;
		recordingActive = isPlaying && recordingArmed;

		if (newValue_ != playingNow(lane) && !recordingActive
		    && (bridge::doc_of(lane)->nodes().empty() || !isPlaying)) {
			actionLogger.recordUnautomatedParamChange(lane);
		}
	}

	// The persistent scalar store write is model-first (ParamSnapshot::applyPatch is the sole writer), and the engine
	// derives its RT state (cursor/interpolation/notify/latch) from the store. Taken only for a resolvable scalar
	// lane that isn't recording automation. Region, recording-active scalar, and not-yet-relocated
	// lanes keep the in-line poke as the writer (it resolves via doc() with the relocate/engine-store fallback, so
	// no lane is dropped).
	if (scalarPath && !recordingActive && ctx.model.resolveParam(address_) != nullptr) {
		const int32_t oldValue = playingNow(lane);
		deluge::snapshot::ParamSnapshot::applyPatch(ctx.model, address_, newValue_, 0, 0, std::nullopt);
		automation::project_scalar_from_store(lane, oldValue, isPlaying);
		deluge::modulation::postLaneCommand(
		    lane, {.kind = deluge::modulation::LaneCommand::Kind::BASE, .value = newValue_}, 0);
		settleCableDepth(lane);
		return Error::NONE;
	}

	// The region store write is model-first for every clock state — applyPatch writes the nodes + base (via
	// the DOM kernel), and projectRegionFromStore derives the engine RT tail (cursor + interpolation-reset /
	// UI-notify + notify) from the branch the kernel took (RegionWriteResult). The undo snapshot is taken AHEAD of
	// the patch, with the same getNewAction + record call setValueForRegion makes, so held-pad region drags
	// coalesce identically. Only not-yet-relocated lanes keep the in-line poke below.
	if (length_ != 0 && lane.timeline != nullptr && ctx.model.resolveParam(address_) != nullptr) {
		// Mirror setValueForRegion's pos>=effectiveLength early return (before any Action), so a held-pad edit beyond
		// the loop is a true no-op — no undo step.
		if (pos_ >= automation::loop_length_of(lane)) {
			return Error::NONE;
		}
		const int32_t oldValue = playingNow(lane);
		const bool automatedBefore = !bridge::doc_of(lane)->nodes().empty();
		Action* action = actionLogger.getNewAction(ActionType::NOTE_EDIT, ActionAddition::ALLOWED);
		if (action != nullptr) {
			action->recordParamChangeIfNotAlreadySnapshotted(lane);
		}
		const deluge::snapshot::RegionContext region = gatherRegionContext(lane, interpolation_, write_ == Write::HOLD);
		std::optional<deluge::project::RegionWriteResult> result =
		    deluge::snapshot::ParamSnapshot::applyPatch(ctx.model, address_, newValue_, pos_, length_, region);
		if (result.has_value()) {
			automation::project_region_from_store(lane, oldValue, automatedBefore, *result);
		}
		deluge::modulation::postLaneCommand(lane,
		                                    {.kind = deluge::modulation::LaneCommand::Kind::REGION,
		                                     .value = newValue_,
		                                     .pos = pos_,
		                                     .length = length_,
		                                     .region = region},
		                                    deluge::modulation::kNodesPerRecordedWrite);
		settleCableDepth(lane);
		return Error::NONE;
	}

	// A scalar write while recording automation, and a lane not yet in the project tree: the engine's own setter.
	automation::set_value_possibly_for_region(lane, newValue_, pos_, length_, interpolation_,
	                                          mayDeleteNodesInLinearRun_);
	settleCableDepth(lane);
	return Error::NONE;
}

void SetParamValue::emitEvent(Context& ctx) {
#if ALPHA_OR_BETA_VERSION
	// Verify the durable ParamAddress still resolves to a live DOM param, proving the feed's addressing end-to-end.
	// The store write is owned by apply() (model-first via ParamSnapshot::applyPatch where the lane resolves;
	// lanes not yet in the tree keep the in-line poke), so emitEvent does not patch.
	if (ctx.model.resolveParam(address_) == nullptr) {
		D_PRINTLN("M4 event feed: SetParamValue address did not resolve to a DOM param");
	}
#else
	(void)ctx;
#endif
}

} // namespace deluge::edits
