#include "model/lane_changes.h"

#include "definitions_cxx.hpp"
#include "libdeluge/system.h"
#include "memory/heaps.h"
#include "model/clip/clip.h"
#include "model/lane_owner.h"
#include "model/mod_controllable/delay_type.h"
#include "model/project_bridge/lane_target.h"
#include "modulation/automation/auto_param.h"
#include "modulation/params/arp_param_set.h"
#include "modulation/params/param_manager.h"
#include "modulation/params/param_set.h"
#include "modulation/patch/patch_cable_set.h"
#include "playback/move_section.h"
#include "processing/engines/audio_engine.h"
#include "processing/players/binding.h"
#include "processing/players/played_set.h"
#include "processing/players/player_commands.h"
#include "processing/players/playing_value.h"
#include "processing/players/reaction_counts.h"
#include "processing/players/unplayed_reactions.h"
#include "processing/sound/sound.h"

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

/// What any set's change makes: the written value to the player playing it, the manager's view flag and next event,
/// the delay's reaction.
void commonEffects(const bridge::LaneTarget& lane, int32_t oldValue, bool automationChanged, bool automatedBefore,
                   bool automatedNow) {
	ParamCollection& collection = *lane.collection;
	// The write's own value (the cursor just written): the player playing this set plays it from its next block, and
	// the interaction tier's next read sees it (a2c2 makes the write carry it)
	const bool currentValueChanged = (oldValue != lane.auto_param->getCurrentValue());
	if (collection.binding() != nullptr && currentValueChanged && !memory::onRenderTier()) {
		const project::lane_play::PlayState& cursor = lane.auto_param->play_state();
		players::postPlayed(collection, lane.param_id, players::PlayerCommand::Kind::TEMPORARY, cursor.value, 0,
		                    cursor.interpolating());
	}
	if (currentValueChanged || automationChanged) {
		lane.manager->notifyParamModifiedInSomeWay(lane, currentValueChanged, automationChanged, automatedNow);
	}
	if (automationChanged && automatedNow) {
		collection.scheduleNow();
	}
	// The interaction tier's writes only: a render writer (automation playback) never lifts a delay from OFF, and an
	// Edit made from the render would allocate there. The host renders on a thread its audio-context check does not
	// see, so the render block is checked too.
	if (!deluge_in_audio_context() && !memory::inRenderBlock()) {
		// A playhead move holds the render off, and the delay's reaction may grow its reserve or log an Edit: it runs
		// once the move's section ends.
		if (playback::MoveEffects::collecting() && delayParamRole(lane) != DelayParamRole::NONE
		    && playback::MoveEffects::defer({lane, oldValue, automatedBefore})) {
			return;
		}
		onDelayParamModified(lane, oldValue, automatedBefore);
	}
}

/// A set no player plays: its reactions through the players' code.
void reactIfUnplayed(const bridge::LaneTarget& lane, SetKind kind, int32_t oldValue, bool automatedNow) {
	if (lane.collection->binding() == nullptr) {
		// The write's own value (the cursor just written; a set a player once played shows its model lane instead,
		// which a cursor-only write leaves behind): a2c2 makes the write carry it
		players::reactUnplayed(lane, kind, lane.param_id, oldValue, lane.auto_param->getCurrentValue(), automatedNow);
	}
}

} // namespace

void onLaneChanged(const bridge::LaneTarget& lane, int32_t oldValue, bool automationChanged, bool automatedBefore,
                   bool automatedNow) {
	const SetKind kind = lane.collection->kind();
	switch (kind) {
	case SetKind::UNPATCHED:
		noteAutomatedSummary(lane, automatedBefore, automatedNow);
		commonEffects(lane, oldValue, automationChanged, automatedBefore, automatedNow);
		break;
	case SetKind::PATCHED:
		noteAutomatedSummary(lane, automatedBefore, automatedNow);
		commonEffects(lane, oldValue, automationChanged, automatedBefore, automatedNow);
		static_cast<PatchedParamSet&>(*lane.collection)
		    .noteSilenceCrossing(lane, oldValue, automatedBefore, automatedNow);
		reactIfUnplayed(lane, kind, oldValue, automatedNow);
		break;
	case SetKind::CABLES:
		commonEffects(lane, oldValue, automationChanged, automatedBefore, automatedNow);
		reactIfUnplayed(lane, kind, oldValue, automatedNow);
		static_cast<PatchCableSet&>(*lane.collection)
		    .noteCableAutomation(*lane.summary, lane.param_id, automatedBefore, automatedNow);
		AudioEngine::mustUpdateReverbParamsBeforeNextRender = true; // as the cable set's notify did, on any change
		DELUGE_COUNT_REACTION(reverb_flag);
		break;
	case SetKind::ARP:
		noteAutomatedSummary(lane, automatedBefore, automatedNow);
		commonEffects(lane, oldValue, automationChanged, automatedBefore, automatedNow);
		// A sound's own arp rate reaches its matrix; a row's or a clip's arp set is read by its arpeggiator
		if (static_cast<ArpParamSet&>(*lane.collection).owner() == arp::Owner::SOUND
		    && lane.param_id == static_cast<int32_t>(arp::param::kRate.value)) {
			reactIfUnplayed(lane, kind, oldValue, automatedNow);
		}
		break;
	case SetKind::EXPRESSION:
		noteAutomatedSummary(lane, automatedBefore, automatedNow);
		commonEffects(lane, oldValue, automationChanged, automatedBefore, automatedNow);
		if (lane.timeline == nullptr) {
			FREEZE_WITH_ERROR("E476"); // expression lanes live only in a clip's or a note row's params
			return;
		}
		reactIfUnplayed(lane, kind, oldValue, automatedNow); // (gated on the clip active, as before)
		break;
	case SetKind::CCS:
		commonEffects(lane, oldValue, automationChanged, automatedBefore, automatedNow);
		reactIfUnplayed(lane, kind, oldValue, automatedNow);
		break;
	}
}

} // namespace deluge::model
