#include "model/lane_changes.h"

import deluge.note_devices.arp.params;
#include "libdeluge/system.h"
#include "memory/heaps.h"
#include "model/lane_change.h"
#include "model/mod_controllable/delay_type.h"
#include "model/project_bridge/lane_target.h"
#include "model/timeline_counter.h" // IWYU pragma: keep — it reaches TimelineCounter members through pointers its headers declare opaquely
#include "modulation/automation/auto_param.h"
#include "modulation/params/arp_param_set.h"
#include "modulation/params/param_manager.h"
#include "modulation/params/param_set.h"
#include "modulation/patch/patch_cable_set.h"
#include "playback/move_section.h"
#include "playback/playback_handler.h"
#include "processing/engines/audio_engine.h"
#include "processing/players/binding.h"
#include "processing/players/player_commands.h"
#include "processing/players/playing_value.h"
#include "processing/players/reaction_counts.h"
#include "processing/players/set_kind.h"
#include "processing/players/unplayed_reactions.h"
#include "processing/sound/sound.h"
#include "project/owner_key.h"
import std.compat;
import deluge.base.contract;

using namespace deluge::site::literals;

namespace deluge::model {
namespace {

using players::SetKind;

/// The set's summary of which of its params are automated (a param set's: its cables keep their own).
void noteAutomatedSummary(const bridge::LaneTarget& lane, bool automatedBefore, bool automatedNow) {
	if (automatedBefore == automatedNow || !lane.collection->isParamSet()) {
		return;
	}
	auto& set = static_cast<ParamSet&>(*lane.collection);
	if (automatedNow) {
		set.paramHasAutomationNow(lane.summary, lane.param_id);
	}
	else {
		set.paramHasNoAutomationNow(lane.summary, lane.param_id);
	}
}

/// What any set's change makes: the change's value to the player playing it, the view's flag by the lane's owner, its
/// player's and timeline's next event, the delay's reaction.
void commonEffects(const bridge::LaneTarget& lane, const LaneChange& change) {
	ParamCollection& collection = *lane.collection;
	// The change's own value: the player playing this set plays it from its next block, and the interaction tier's next
	// read sees it
	const bool currentValueChanged = change.before != change.after;
	if (collection.binding() != nullptr && currentValueChanged && !memory::onRenderTier()) {
		players::postPlayed(lane, players::PlayerCommand::Kind::TEMPORARY, change.after, 0, change.keeps_interpolation);
	}
	if (change.automation_changed && change.automated_now) {
		// The lane now automated plays from now while the clock runs and its timeline (if any) plays automation: its
		// player looks again at every set it plays, and the timeline for its next event
		if (playbackHandler.isEitherClockActive()
		    && (lane.timeline == nullptr || lane.timeline->isPlayingAutomationNow())) {
			if (players::Binding* binding = collection.binding()) {
				binding->schedule_all_now();
			}
			if (lane.timeline != nullptr) {
				lane.timeline->expectEvent();
			}
		}
		collection.scheduleNow();
	}
	if (currentValueChanged) {
		modulation::tellViewPlayedValueChanged(lane.address ? std::optional{project::OwnerKey::of(*lane.address)}
		                                                    : std::nullopt);
	}
	// The interaction tier's writes only: a render writer (automation playback) never lifts a delay from OFF, and an
	// Edit made from the render would allocate there. The host renders on a thread its audio-context check does not
	// see, so the render block is checked too.
	if (!deluge_in_audio_context() && !memory::inRenderBlock()) {
		// A playhead move holds the render off, and the delay's reaction may grow its reserve or log an Edit: it runs
		// once the move's section ends.
		if (playback::MoveEffects::collecting() && delayParamRole(lane) != DelayParamRole::NONE
		    && playback::MoveEffects::defer({lane, change.before, change.automated_before})) {
			return;
		}
		onDelayParamModified(lane, change.before, change.automated_before);
	}
}

/// A set no player plays: its reactions through the players' code, with the change's own value.
void reactIfUnplayed(const bridge::LaneTarget& lane, SetKind kind, const LaneChange& change) {
	if (lane.collection->binding() == nullptr) {
		players::reactUnplayed(lane, kind, lane.param_id, change.before, change.after, change.automated_now);
	}
}

} // namespace

void onLaneChanged(const bridge::LaneTarget& lane, const LaneChange& change) {
	const SetKind kind = lane.collection->kind();
	switch (kind) {
	case SetKind::UNPATCHED:
		noteAutomatedSummary(lane, change.automated_before, change.automated_now);
		commonEffects(lane, change);
		break;
	case SetKind::PATCHED:
		noteAutomatedSummary(lane, change.automated_before, change.automated_now);
		commonEffects(lane, change);
		static_cast<PatchedParamSet&>(*lane.collection).noteSilenceCrossing(lane, change);
		reactIfUnplayed(lane, kind, change);
		break;
	case SetKind::CABLES:
		commonEffects(lane, change);
		reactIfUnplayed(lane, kind, change);
		static_cast<PatchCableSet&>(*lane.collection)
		    .noteCableAutomation(*lane.summary, lane.param_id, change.automated_before, change.automated_now);
		AudioEngine::mustUpdateReverbParamsBeforeNextRender = true; // as the cable set's notify did, on any change
		DELUGE_COUNT_REACTION(reverb_flag);
		break;
	case SetKind::ARP:
		noteAutomatedSummary(lane, change.automated_before, change.automated_now);
		commonEffects(lane, change);
		// A sound's own arp rate reaches its matrix; a row's or a clip's arp set is read by its arpeggiator
		if (static_cast<ArpParamSet&>(*lane.collection).owner() == note_devices::arp::params::Owner::Sound
		    && lane.param_id == static_cast<int32_t>(note_devices::arp::params::kRate.value)) {
			reactIfUnplayed(lane, kind, change);
		}
		break;
	case SetKind::EXPRESSION:
		noteAutomatedSummary(lane, change.automated_before, change.automated_now);
		commonEffects(lane, change);
		// expression lanes live only in a clip's or a note row's params
		deluge::contract::check(lane.timeline != nullptr, "E476"_f);
		reactIfUnplayed(lane, kind, change); // (gated on the clip active, as before)
		break;
	case SetKind::CCS:
		commonEffects(lane, change);
		reactIfUnplayed(lane, kind, change);
		break;
	}
}

} // namespace deluge::model
