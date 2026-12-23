#include "storage/load/preset_acquirer.h"

import std.compat;

#include "base/notify/dirty_set.h"
#include "base/notify/outcome.h"
#include "board_config.h"
#include "definitions_cxx.hpp"
#include "model/clip/instrument_clip.h"
#include "model/edits/track_edits.h"
#include "model/instrument/instrument.h"
#include "model/mod_controllable/delay_type.h"
#include "model/model_stack.h"
#include "model/project_bridge/media_pool.h"
#include "model/project_bridge/song_live.h"
#include "model/session/output_swaps.h"
#include "model/session/session_model.h"
#include "model/song/song.h"
#include "project/topology/ids.h"
#include "storage/load/instrument_load.h"
#include "storage/load/preset_follow_ups.h"
#include "storage/load/preset_load_queries.h"
#include "storage/preset_acquisition.h"
#include "util/functions.h"
#include "util/outcome.h"

using deluge::storage::load::instrumentLoad;
using deluge::storage::load::InstrumentLoadRequest;
using deluge::storage::load::isOnOutputList;

namespace deluge::storage::load {

PLACE_SDRAM_BSS PresetAcquirer presetAcquirer{};

namespace {

/// @return How @p consumer's gesture replaces an instrument.
deluge::base::notify::Replacement replacementOf(deluge::storage::PresetConsumer consumer) {
	using deluge::base::notify::Replacement;
	using deluge::storage::PresetConsumer;
	switch (consumer) {
	case PresetConsumer::ArrangerChangeType:
	case PresetConsumer::SessionChangeType:
	case PresetConsumer::SessionRowsChangeType:
	case PresetConsumer::ViewChangeTypeMinder:
	case PresetConsumer::KeyboardChangeType:
		return Replacement::TypeChange;
	case PresetConsumer::ArrangerNavigate:
	case PresetConsumer::SessionNavigate:
	case PresetConsumer::ViewNavigateClipPreset:
		return Replacement::PresetStep;
	default:
		return Replacement::NewInstrument;
	}
}

/// @brief Tell the scenes the gesture's instrument arrived.
/// @brief Report a completed gesture, once its consumer's tail has run: every completed gesture reports, taken or not.
/// @param clip The request's clip id, taken before the tail ran: the tail may replace the clip.
///
/// The instrument is still alive here: a parsed preset the tail did not take is deleted only after. `clip_screen` is
/// false: only the CV switch reads it, and the acquirer never raises one.
void raiseReplaced(const deluge::storage::PresetRequest& request, const deluge::storage::AcquireResult& acquired,
                   uint32_t clip) {
	using deluge::base::notify::kNoId;
	deluge::outcome::raise(
	    deluge::base::notify::OutcomeKind::InstrumentReplaced,
	    deluge::base::notify::InstrumentOutcome{
	        .clip = clip,
	        .output = acquired.instrument != nullptr ? acquired.instrument->id().value_or(kNoId) : kNoId,
	        .how = replacementOf(request.consumer),
	        .clip_screen = false});
}

} // namespace

bool PresetAcquirer::dispatch(const deluge::storage::PresetRequest& request) {
	return instrumentLoad.request({.kind = InstrumentLoadRequest::Kind::Acquire, .preset = request}).accepted();
}

bool PresetAcquirer::inFlight() const {
	return instrumentLoad.acquisitionInFlight();
}

bool PresetAcquirer::isStillLive(Instrument* instrument) {
	return isOnOutputList(instrument, currentSong->live.media.first_output);
}

bool PresetAcquirer::begin(const deluge::storage::PresetRequest& request, deluge::storage::AcquireWalkSpec* walk) {
	using deluge::storage::AcquireWalk;
	using deluge::storage::PresetConsumer;
	if (request.oldInstrument != nullptr && !isStillLive(request.oldInstrument)) {
		return false;
	}
	switch (request.consumer) {
	case PresetConsumer::ArrangerChangeType:
	case PresetConsumer::SessionChangeType:
		// Song::changeOutputType()'s Synth/Kit arm: the first preset of the type nobody in the song uses.
		*walk = {.walk = AcquireWalk::Unlaunched,
		         .outputType = request.outputType,
		         .availability = Availability::INSTRUMENT_UNUSED,
		         .dirPath = getInstrumentFolder(request.outputType)};
		return true;
	case PresetConsumer::ViewChangeTypeMinder:
	case PresetConsumer::SessionRowsChangeType:
	case PresetConsumer::KeyboardChangeType: {
		alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
		ModelStackWithTimelineCounter* modelStack =
		    setupModelStackWithTimelineCounter(modelStackMemory, currentSong, request.clip);
		return request.clip->beginChangeOutputType(modelStack, request.outputType, request.from_song_view, walk);
	}
	case PresetConsumer::ArrangerNavigate:
	case PresetConsumer::SessionNavigate:
		// Song::navigateThroughPresetsForInstrument()'s prologue.
		currentSong->ensureAllInstrumentsHaveAClipOrBackedUpParamManager("E063", "H063");
		*walk = {.walk = AcquireWalk::Navigate,
		         .outputType = request.oldInstrument->type,
		         .availability = Availability::INSTRUMENT_UNUSED,
		         .dirPath = request.oldInstrument->dirPath,
		         .name = request.oldInstrument->name,
		         .offset = request.offset,
		         .oldInstrument = request.oldInstrument,
		         .blink = true};
		return true;
	case PresetConsumer::ViewNavigateClipPreset: {
		Availability availabilityRequirement;
		(void)currentSong->shouldOldOutputBeReplaced(request.clip, request.from_song_view, &availabilityRequirement);
		*walk = {.walk = AcquireWalk::Navigate,
		         .outputType = request.oldInstrument->type,
		         .availability = availabilityRequirement,
		         .dirPath = request.oldInstrument->dirPath,
		         .name = request.oldInstrument->name,
		         .offset = request.offset,
		         .oldInstrument = request.oldInstrument,
		         .blink = false};
		return true;
	}
	case PresetConsumer::BlankSongPreset:
		// The blank song's first preset: the first SYNTHS preset there is, with the song's own default synth left out
		// of the walk -- it is named "0", so a walk that counted it would land on it.
		*walk = {.walk = AcquireWalk::Unlaunched,
		         .outputType = OutputType::SYNTH,
		         .availability = Availability::ANY,
		         .includeSong = false,
		         .dirPath = getInstrumentFolder(OutputType::SYNTH)};
		return true;
	case PresetConsumer::ArrangerNewInstrument:
		// deluge::ports::create_track(): the first synth preset nobody in the song uses.
		*walk = {.walk = AcquireWalk::Unlaunched,
		         .outputType = OutputType::SYNTH,
		         .availability = Availability::INSTRUMENT_UNUSED,
		         .dirPath = getInstrumentFolder(OutputType::SYNTH)};
		return true;
	case PresetConsumer::SessionNewTrack:
	case PresetConsumer::SessionNewTrackGrid:
	case PresetConsumer::SessionNewTrackClone:
		// setPresetOrNextUnlaunchedOne(): the first preset of the type nobody in the song uses. A clone's type is its
		// source clip's.
		*walk = {.walk = AcquireWalk::Unlaunched,
		         .outputType = request.outputType,
		         .availability = Availability::INSTRUMENT_UNUSED,
		         .dirPath = getInstrumentFolder(request.outputType)};
		return true;
	case PresetConsumer::MinderNewInstrument:
	case PresetConsumer::ViewNewInstrument:
	case PresetConsumer::KeyboardNewInstrument:
		// InstrumentClipMinder::createNewInstrument(): a new blank Instrument, under a slot name no preset has.
		*walk = {.walk = AcquireWalk::UnusedSlot,
		         .outputType = request.outputType,
		         .dirPath = getInstrumentFolder(request.outputType)};
		return true;
	}
	return false;
}

void PresetAcquirer::deliver(const deluge::storage::PresetRequest& request,
                             const deluge::storage::AcquireResult& acquired) {
	runFollowUp(request, acquired);
	if (acquired.loadedFromFile && acquired.instrument != nullptr
	    && !isOnOutputList(acquired.instrument, currentSong->live.media.first_output)
	    && !currentSong->live.parked.has(*acquired.instrument)) {
		currentSong->deleteOutput(acquired.instrument); // parsed for this gesture, never taken into the song
	}
}

void PresetAcquirer::runFollowUp(const deluge::storage::PresetRequest& request,
                                 const deluge::storage::AcquireResult& acquired) {
	using deluge::storage::PresetConsumer;
	// A coalesced request can carry a stale `oldInstrument` -- see isStillLive()'s
	// doc. Consumers that never set it (ArrangerNewInstrument) leave it null, so the `!= nullptr`
	// guard skips this check for them rather than abandoning every follow-up that doesn't use it.
	if (request.oldInstrument != nullptr && !isStillLive(request.oldInstrument)) {
		return;
	}
	const uint32_t clip = request.clip != nullptr ? request.clip->id() : deluge::base::notify::kNoId;
	switch (request.consumer) {
	// Their tails are view code: the shell host installed them (`set_follow_up`).
	case PresetConsumer::BlankSongPreset:
	case PresetConsumer::ArrangerNewInstrument:
	case PresetConsumer::ArrangerChangeType:
	case PresetConsumer::ArrangerNavigate:
	case PresetConsumer::MinderNewInstrument:
	case PresetConsumer::ViewNewInstrument:
	case PresetConsumer::KeyboardNewInstrument:
		(void)run_follow_up(request, acquired);
		break;
	case PresetConsumer::ViewChangeTypeMinder:
	case PresetConsumer::SessionRowsChangeType:
	case PresetConsumer::KeyboardChangeType:
		// The completion change_output_type's MIDI/CV arm runs too, so each caller's tail runs from one place.
		(void)deluge::model::output_swaps::complete_change_output_type_for(
		    request.consumer, request.outputType, *request.clip, request.doBlink, request.from_song_view, &acquired);
		break;
	case PresetConsumer::ViewNavigateClipPreset:
		deluge::model::output_swaps::complete_navigate_presets_for_clip(request.offset, *request.clip, request.doBlink,
		                                                                request.from_song_view, &acquired);
		break;
	case PresetConsumer::SessionChangeType:
		deluge::model::session_model::complete_change_output_type(request.outputType, request.oldInstrument, &acquired,
		                                                          request.opening.value_or(deluge::edits::kTrackStep));
		break;
	case PresetConsumer::SessionNavigate:
		deluge::model::session_model::complete_navigate(
		    request.offset, request.oldInstrument, &acquired,
		    request.opening.value_or(
		        deluge::edits::preset_step_on(deluge::project::TrackId{request.oldInstrument->id().value_or(0)})));
		break;
	case PresetConsumer::SessionNewTrack:
		deluge::model::session_model::complete_new_track(request.outputType, request.clipIndex, &acquired);
		break;
	case PresetConsumer::SessionNewTrackGrid:
		// The session scene takes the new track's clip at its next tick, which this wakes; the new track redraws all.
		if (deluge::model::session_model::grid_new_track(request.outputType, request.targetSection, &acquired)) {
			deluge::base::notify::raise(deluge::base::notify::Dirty::OutputChanged);
			deluge::outcome::follow_up(deluge::base::notify::FollowUp::ArmTickSoon);
		}
		break;
	case PresetConsumer::SessionNewTrackClone:
		deluge::model::session_model::complete_new_track_clone(request.targetSection, request.sourceClip, &acquired);
		break;
	}
	raiseReplaced(request, acquired, clip);
	// The loaded preset's delays: types a file saved without worked out, reserves set, now it is in the song.
	deluge::model::settleLoadedDelays(*currentSong);
}

} // namespace deluge::storage::load
