#include "gui/ui/load/preset_acquirer.h"
#include "base/notify/dirty_set.h"
#include "definitions_cxx.hpp"
#include "gui/ui/load/instrument_load.h"
#include "gui/ui/load/preset_load_queries.h"
#include "gui/ui/shell_host/session_model.h"
#include "gui/ui/shell_runtime.h"
#include "gui/views/arranger_view.h"
#include "gui/views/instrument_clip_view.h"
#include "gui/views/keyboard_root.h"
#include "gui/views/session_view.h"
#include "gui/views/view.h"
#include "model/action/action_logger.h"
#include "model/clip/instrument_clip.h"
#include "model/instrument/instrument.h"
#include "model/mod_controllable/delay_type.h"
#include "model/model_stack.h"
#include "model/song/song.h"
#include "util/functions.h"

namespace deluge::gui {

PLACE_SDRAM_BSS PresetAcquirer presetAcquirer{};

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
	case PresetConsumer::ViewChangeType:
	case PresetConsumer::ViewChangeTypeMinder:
	case PresetConsumer::SessionRowsChangeType:
	case PresetConsumer::KeyboardChangeType: {
		alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
		ModelStackWithTimelineCounter* modelStack =
		    setupModelStackWithTimelineCounter(modelStackMemory, currentSong, request.clip);
		return request.clip->beginChangeOutputType(modelStack, request.outputType, walk);
	}
	case PresetConsumer::ArrangerNavigate:
	case PresetConsumer::SessionNavigate:
		// Song::navigateThroughPresetsForInstrument()'s prologue.
		actionLogger.deleteAllLogs();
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
		(void)currentSong->shouldOldOutputBeReplaced(request.clip, &availabilityRequirement);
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
		// ArrangerView::createNewInstrument(): the first synth preset nobody in the song uses.
		*walk = {.walk = AcquireWalk::Unlaunched,
		         .outputType = OutputType::SYNTH,
		         .availability = Availability::INSTRUMENT_UNUSED,
		         .dirPath = getInstrumentFolder(OutputType::SYNTH)};
		return true;
	case PresetConsumer::SessionNewTrack:
	case PresetConsumer::SessionNewTrackEnter:
	case PresetConsumer::SessionNewTrackSelect:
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
	    && !isOnOutputList(acquired.instrument, currentSong->live.media.first_hibernating_instrument)) {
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
	switch (request.consumer) {
	case PresetConsumer::BlankSongPreset: {
		// The swap replaces the default synth, which the knobs still name if its clip was the one on screen: they move
		// on to the preset that replaced it.
		const std::optional<uint32_t> defaultSynth =
		    currentSong->blankPresetInstrument != nullptr ? currentSong->blankPresetInstrument->id() : std::nullopt;
		const auto* knobs = std::get_if<deluge::ui::controls::SoundFocus>(&view.knobFocus().owner);
		const bool knobsOnDefault = knobs != nullptr && defaultSynth
		                            && knobs->slot.kind == deluge::project::SlotAddress::Kind::OUTPUT
		                            && knobs->slot.id == *defaultSynth;
		if (!currentSong->completeBlankPreset(acquired)) {
			break;
		}
		if (knobsOnDefault) {
			view.setActiveModControllableTimelineCounter(acquired.instrument->getActiveClip());
		}
		// The screen drew the default synth's name before the preset arrived: show the preset's, as a song that
		// starts on it does.
		renderUIsForOled();
		break;
	}
	case PresetConsumer::ArrangerNewInstrument:
		arrangerView.completeNewInstrument(request.yPressed, request.yPressedRaw, request.renderUi, acquired);
		break;
	case PresetConsumer::ArrangerChangeType:
		arrangerView.completeChangeOutputType(request.outputType, request.oldInstrument, request.yPressed, &acquired);
		break;
	case PresetConsumer::ArrangerNavigate:
		arrangerView.completeNavigateThroughPresets(request.offset, request.oldInstrument, request.yPressed, &acquired);
		break;
	case PresetConsumer::ViewChangeType:
	case PresetConsumer::ViewChangeTypeMinder:
	case PresetConsumer::SessionRowsChangeType:
	case PresetConsumer::KeyboardChangeType:
		// All four route through the same per-consumer completion changeOutputType()'s synchronous
		// MIDI/CV arm also uses, so each caller's redraw/LED tail runs from exactly one place either
		// way -- see View::completeChangeOutputTypeFor()'s doc.
		(void)view.completeChangeOutputTypeFor(request.consumer, request.outputType, request.clip, request.doBlink,
		                                       &acquired);
		break;
	case PresetConsumer::ViewNavigateClipPreset:
		view.completeNavigateThroughPresetsForInstrumentClip(request.offset, request.clip, request.doBlink, &acquired);
		break;
	case PresetConsumer::SessionChangeType:
		sessionView.completeChangeOutputType(request.outputType, request.oldInstrument, &acquired);
		break;
	case PresetConsumer::SessionNavigate:
		sessionView.completeNavigate(request.offset, request.oldInstrument, &acquired);
		break;
	case PresetConsumer::SessionNewTrack:
		sessionView.completeNewTrack(request.outputType, request.xPressed, request.yPressed, request.clipIndex,
		                             request.shiftHeld, &acquired);
		break;
	case PresetConsumer::SessionNewTrackEnter:
		sessionView.completeNewTrackGridEnter(request.outputType, request.packedXY, request.padStillPressed, &acquired);
		sessionView.endHoldIfPressOver(request.packedXY);
		break;
	case PresetConsumer::SessionNewTrackSelect:
		sessionView.completeNewTrackGridSelect(request.outputType, request.packedXY, request.padStillPressed,
		                                       &acquired);
		sessionView.endHoldIfPressOver(request.packedXY);
		break;
	case PresetConsumer::SessionNewTrackGrid:
		// The session scene takes the new track's clip at its next tick, which this wakes; the new track redraws all.
		if (deluge::gui::session_model::grid_new_track(request.outputType, request.targetSection, &acquired)) {
			deluge::base::notify::raise(deluge::base::notify::Dirty::OutputChanged);
			deluge::gui::ui::ShellRuntime::armTickSoon();
		}
		break;
	case PresetConsumer::SessionNewTrackClone:
		sessionView.completeNewTrackClone(request.targetSection, request.sourceClip, &acquired);
		break;
	case PresetConsumer::MinderNewInstrument:
		// InstrumentClipMinder::completeNewInstrument() (the leaf underneath) reads only its `clip`
		// parameter and global Song state, never `this` -- so which InstrumentClipMinder-derived
		// instance runs it is interchangeable; instrumentClipView is used here only because it is
		// already referenced nearby, the same idiom completeChangeOutputTypeFor()'s ViewChangeTypeMinder
		// arm uses for setLedStates().
		instrumentClipView.InstrumentClipMinder::completeNewInstrument(request.clip, request.outputType, request.isDx,
		                                                               acquired);
		break;
	case PresetConsumer::ViewNewInstrument:
		instrumentClipView.completeNewInstrument(request.clip, request.outputType, request.isDx, acquired);
		break;
	case PresetConsumer::KeyboardNewInstrument:
		// Same tail as ViewNewInstrument, plus the layout refresh keyboard_screen.cpp needs -- see
		// PresetConsumer::KeyboardNewInstrument's doc. Gated on the same "did it actually create" bool
		// completeNewInstrument() already returns, so a failed acquisition (no unused slot, OOM) does
		// not refresh the layout for nothing.
		//
		// ALSO gated on request.clip still being current: unlike the LED tail beside it (setLedStates(),
		// a pure "show the truth" read), selectLayout() both reads AND WRITES per-clip model state
		// (keyboardState.layout) -- if the current clip changed between dispatch and this
		// completion running, writing through getCurrentInstrumentClip() would set the layout on the
		// WRONG clip. request.clip already survived the liveness guard above; comparing it against
		// what's current now is what makes the write itself safe, not just the pointer.
		if (instrumentClipView.completeNewInstrument(request.clip, request.outputType, request.isDx, acquired)
		    && getCurrentInstrumentClip() == request.clip) {
			keyboardLayoutRefresh();
		}
		break;
	}
	// The loaded preset's delays: types a file saved without worked out, reserves set, now it is in the song.
	deluge::model::settleLoadedDelays(*currentSong);
}

} // namespace deluge::gui
