/*
 * Copyright © 2014-2023 Synthstrom Audible Limited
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

#include "model/clip/clip.h"
#include "definitions_cxx.hpp"
#include "gui/ui/root_ui.h"
#include "gui/ui/ui.h"
#include "gui/views/automation_view.h"
#include "gui/views/view.h"
#include "io/debug/log.h"
#include "io/midi/midi_follow.h"
#include "memory/general_memory_allocator.h"
#include "model/action/action_logger.h"
#include "model/clip/audio_clip.h"
#include "model/clip/clip_instance.h"
#include "model/clip/instrument_clip.h"
#include "model/consequence/consequence_clip_begin_linear_record.h"
#include "model/consequence/consequence_output_existence.h"
#include "model/edits/clip_address_for.h"
#include "model/output.h"
#include "model/project_bridge/midi_command.h"
#include "model/project_bridge/param_selection.h"
#include "model/project_bridge/topology_bridge.h"
#include "model/song/song.h"
#include "modulation/automation/auto_param.h"
#include "modulation/params/param_manager.h"
#include "modulation/params/param_set.h"
#include "playback/mode/playback_mode.h"
#include "playback/move_section.h"
#include "playback/playback_handler.h"
#include "playback/playhead_checks.h"
#include "processing/sound/sound_instrument.h"
#include "storage/storage_manager.h"
#include "storage/value.h"
#include "util/notify.h"
#include <atomic>
#include <initializer_list>
#include <new>

using namespace deluge;

namespace params = deluge::modulation::params;

uint32_t loopRecordingCandidateRecentnessNextValue = 1;

Clip::Clip(ClipType newType, Song& song, uint32_t loadedId) : type(newType) {
	// Use the loaded file id when known (id-first construction), else mint from the per-song counter. Bind the DOM
	// structure record under that id in the ctor: docClip_ is authoritative and never null, so the clip works
	// immediately.
	id_ = loadedId != 0 ? loadedId : song.generateNewClipId();
	docClip_ = &song.project.getOrCreateDocClip({.clip_id = id_});
	soloingInSessionMode = false;
	armState = ArmState::OFF;
	activeIfNoSolo = true;
	activeIfNoSoloBeforeStemExport = activeIfNoSolo;
	exportStem = false;
	wasActiveBefore = false; // Want to set this default in case a Clip was created during playback

	setSection(0);
	output = nullptr;
	beingRecordedFromClip = nullptr;
	isPendingOverdub = false;
	isUnfinishedAutoOverdub = false;
	setColourOffset(-60);
	overdubNature = OverDubType::Normal;
	originalLength = 0;
	armedForRecording = true;
	setLaunchStyle(LaunchStyle::DEFAULT);
	// A record reused under this id starts as a new clip's: no name, forward, holding no values of its own.
	docClip_->name.clear();
	docClip_->sequence_direction = SequenceDirection::FORWARD;
	docClip_->values = {};
	fillEventAtTickCount = 0;

	// initialize automation clip view variables
	onAutomationClipView = false;
	lastSelectedParamShortcutX = kNoSelection;
	lastSelectedParamShortcutY = kNoSelection;
	lastSelectedParamArrayPosition = 0;
	lastSelectedOutputType = OutputType::NONE;
	lastSelectedPatchSource = PatchSource::NONE;
	// end initialize of automation clip view variables

	sequenceDirectionMode = SequenceDirection::FORWARD;
}

namespace {
/// Clips destroyed while a reference the render reads between blocks still pointed at them. Always on; relaxed,
/// because it is evidence, not synchronisation: a Clip may be destroyed on one tier while the count is read on another.
std::atomic<int32_t> g_clipsDestroyedWhileReferenced{0};

/// Whether @p output is in @p song's main or hibernating list. Compares pointers only, so an output already freed is
/// never dereferenced.
bool outputIsInSong(Song const& song, Output const* output) {
	for (Output const* o = song.live.media.first_output; o != nullptr; o = o->next) {
		if (o == output) {
			return true;
		}
	}
	for (Output const* o = song.live.media.first_hibernating_instrument; o != nullptr; o = o->next) {
		if (o == output) {
			return true;
		}
	}
	return false;
}

/// Whether anything the render reads between blocks still points at @p clip: the current song's currentClip or
/// syncScalingClip, another of its clips' beingRecordedFromClip, or the activeClip of an output the current song still
/// holds. Only the current song is looked at: the render reaches clips through currentSong alone.
bool renderStillReferences(Clip* clip) {
	if (currentSong == nullptr) {
		return false;
	}
	if (currentSong->getCurrentClip() == clip || currentSong->live.sync_scaling_clip == clip) {
		return true;
	}
	for (ClipArray const* array :
	     {&currentSong->live.clips.session_clips, &currentSong->live.clips.arrangement_only_clips}) {
		for (Clip const* other : *array) {
			if (other != clip && other->beingRecordedFromClip == clip) {
				return true;
			}
		}
	}
	return clip->output != nullptr && outputIsInSong(*currentSong, clip->output)
	       && clip->output->getActiveClip() == clip;
}
} // namespace

int32_t Clip::clipsDestroyedWhileReferenced() {
	return g_clipsDestroyedWhileReferenced.load(std::memory_order_relaxed);
}

Clip::~Clip() {
	// A deleted clip reaches here through AudioEngine::retire(), after the render let go of everything it held of it,
	// or from ~Song(), once the whole song is unreachable (currentSong is null or already another song). Either way
	// nothing the render reads may still point here.
	if (renderStillReferences(this)) {
		g_clipsDestroyedWhileReferenced.fetch_add(1, std::memory_order_relaxed);
	}
#if ALPHA_OR_BETA_VERSION
	if (currentSong != nullptr && currentSong->getCurrentClip() == this) {
		FREEZE_WITH_ERROR("E471");
	}
#endif
	// AudioEngine::retire() already took a deleted clip out of MIDI follow's held-note table; this covers the clips
	// destroyed without a retire (discarded during creation, a song torn down whole).
	midiFollow.removeClip(this);
	// Drop this clip's DOM structural record so the tree store doesn't accumulate dead entries. Guarded on
	// the record being currentSong's: a whole song is torn down with currentSong null or already another song (whose
	// clip ids may collide with this one's), and its entire project (clip_structure included) goes with it, so no
	// per-clip removal is needed then. An undoable delete keeps the Clip object alive in its
	// consequence, so ~Clip — hence this removal — runs only when the clip is genuinely gone (the DocClip survives
	// across undo/redo, matching the object).
	if (currentSong && isDomBound()) {
		std::optional<deluge::project::ClipAddress> addr = deluge::edits::clipAddressFor(*this);
		if (addr && currentSong->project.resolveClip(*addr) == docClip_) {
			currentSong->project.removeDocClip(*addr);
		}
	}
}

// This is more exhaustive than copyBasicsFrom(), and is designed to be used *between* different Clip types, just for
// the things which Clips have in common
void Clip::cloneFrom(Clip const* otherClip) {
	Clip::copyBasicsFrom(otherClip);
	soloingInSessionMode = otherClip->soloingInSessionMode;
	armState = otherClip->armState;
	activeIfNoSolo = otherClip->activeIfNoSolo;
	wasActiveBefore = otherClip->wasActiveBefore;
	muteMIDICommand = otherClip->muteMIDICommand;
	lastProcessedPos = otherClip->lastProcessedPos;
	repeatCount = otherClip->repeatCount;
	armedForRecording = otherClip->armedForRecording;
	setLaunchStyle(otherClip->launchStyle());
}

void Clip::copyBasicsFrom(Clip const* otherClip) {
	setLoopLength(otherClip->loopLength());
	setColourOffset(otherClip->colourOffset());
	// modKnobMode = otherClip->modKnobMode;
	setSection(otherClip->section());
	setLaunchStyle(otherClip->launchStyle());
	onAutomationClipView = otherClip->onAutomationClipView;
}

void Clip::setupForRecordingAsAutoOverdub(Clip* existingClip, Song* song, OverDubType newOverdubNature) {
	copyBasicsFrom(existingClip);

	uint32_t newLength = existingClip->loopLength();

	if (newOverdubNature != OverDubType::ContinuousLayering) {
		uint32_t currentScreenLength = currentSong->persistentView.xZoom[NAVIGATION_CLIP] << kDisplayWidthMagnitude;

		// If new length is a multiple of screen length, just use screen length
		if ((newLength % currentScreenLength) == 0) {
			newLength = currentScreenLength;
		}
	}

	setLoopLength(originalLength = newLength);

	soloingInSessionMode = existingClip->soloingInSessionMode;
	armState = ArmState::ON_NORMAL;
	activeIfNoSolo = false;
	wasActiveBefore = false;
	isPendingOverdub = true;
	isUnfinishedAutoOverdub = true;
}

bool Clip::cancelAnyArming() {
	if (armState != ArmState::OFF) {
		armState = ArmState::OFF;
		return true;
	}
	return false;
}

int32_t Clip::getMaxZoom() {
	int32_t maxLength = getMaxLength();
	uint32_t thisLength = kDisplayWidth * 3;
	while (thisLength < maxLength) {
		thisLength <<= 1;
	}
	return thisLength >> kDisplayWidthMagnitude;
}

uint32_t Clip::getLivePos() const {
	int32_t currentPosHere = lastProcessedPos;

	int32_t numSwungTicksInSinceLastActioned = playbackHandler.getNumSwungTicksInSinceLastActionedSwungTick();

	if (currentlyPlayingReversed) {
		numSwungTicksInSinceLastActioned = -numSwungTicksInSinceLastActioned;
	}

	int32_t livePos = currentPosHere + numSwungTicksInSinceLastActioned;
	if (livePos < 0) {
		livePos += loopLength(); // Could happen if reversing and currentPosHere is 0.
	}

	return livePos;
}

uint32_t Clip::getActualCurrentPosAsIfPlayingInForwardDirection() {
	int32_t actualPos = lastProcessedPos;

	int32_t numSwungTicksInSinceLastActioned = playbackHandler.getNumSwungTicksInSinceLastActionedSwungTick();

	if (currentlyPlayingReversed) {
		actualPos = loopLength() - actualPos;
	}

	actualPos += numSwungTicksInSinceLastActioned;

	return actualPos;
}

int32_t Clip::getCurrentPosAsIfPlayingInForwardDirection() {
	int32_t posToReturn = lastProcessedPos;

	if (currentlyPlayingReversed) {
		posToReturn = loopLength() - posToReturn;
	}

	return posToReturn;
}

int32_t Clip::getLastProcessedPos() const {
	return lastProcessedPos;
}

Clip* Clip::getClipBeingRecordedFrom() {
	if (beingRecordedFromClip) {
		return beingRecordedFromClip;
	}
	else {
		return this;
	}
}

bool Clip::isArrangementOnlyClip() const {
	return (section() == 255);
}

bool Clip::isActiveOnOutput() {
	return (output->getActiveClip() == this);
}

// Note: it's now the caller's job to increment currentPos before calling this! But we check here whether it's looped
// and needs setting back to "0". We may change the TimelineCounter in the modelStack if new Clip got created.
void Clip::processCurrentPos(ModelStackWithTimelineCounter* modelStack, uint32_t ticksSinceLast) {

	// Firstly, a bit of stuff that has to be dealt with ideally before calling posReachedEnd(), and definitely before
	// we think about pingponging while in reverse. The consequence of not doing this is only apparent in one special
	// case, where a NoteRow contains just one tail-less sound (e.g. kick sample) right on beat "0". Pingponging breaks
	// in such a case. Reason being, when coming back from right to left, lastProcessedPos keeps going into the
	// negative, because there are no events, and eventually reaches -loopLength() when we get here. We need to have our
	// wrapping-negative-lastProcessedPos-to-positive code here at the start, so it can be correctly wrapped up to
	// exactly 0 - because various places below check if lastProcessedPos == 0.
	if (currentlyPlayingReversed) {
		// So yeah, if actually got left of zero, it's time to loop/wrap. Normally this wouldn't happen if pingponging
		// because direction changes right when we hit zero. Except the case discussed above, where actually our getting
		// left of 0 is something that happens when we start moving in reverse, regardless of whether it happened as
		// part of a pingpong.
		if (lastProcessedPos < 0) {

			// But in some cases, we might have got here and still need to pingpong (if length changed or something?),
			// so go check that. Actually wait, don't, because doing one normal pingpong from forward to reverse will
			// put us in this position, and we don't want to do a second pingpong right after, or else there's
			// effectively no proper pingpong! if (sequenceDirectionMode == SequenceDirection::PINGPONG) goto
			// doPingpongReversed;

			lastProcessedPos += loopLength();
			// repeatCount++;
		}
	}

	// If we've reached the end, need to call posReachedEnd() - but that just deals with stuff like extending and
	// appending Clips. It doesn't deal with the wrapping and pingponging stuff that this function is mostly concerned
	// with.
	int32_t endPos = currentlyPlayingReversed ? 0 : loopLength();
	if (lastProcessedPos == endPos && repeatCount >= 0) {
		posReachedEnd(modelStack); // This may alter length, changing what happens in the below if statements, which is
		                           // why we can't combine this.
		if (modelStack->getTimelineCounter() != this) {
			return; // Why exactly?
		}
	}

	int32_t ticksTilEnd;
	bool didPingpong = false;

	if (currentlyPlayingReversed) {
		// Normally we do the pingpong when we hit pos 0, so the direction will change and we'll start going right again
		// now, in time for NoteRows and stuff to know the direction as they're processed and predict what notes we're
		// going to hit next etc.
		if (!lastProcessedPos) { // Possibly only just became the case, above.
			repeatCount++;
			if (sequenceDirectionMode == SequenceDirection::PINGPONG) {
				lastProcessedPos = -lastProcessedPos; // In case it did get left of zero.
				currentlyPlayingReversed = !currentlyPlayingReversed;
				pingpongOccurred(modelStack);
				didPingpong = true;
				goto playingForwardNow;
			}
		}

		ticksTilEnd = lastProcessedPos;
		if (!ticksTilEnd) {
			ticksTilEnd = loopLength();
		}
	}

	else {
playingForwardNow:
		ticksTilEnd = loopLength() - lastProcessedPos;
		if (ticksTilEnd
		    <= 0) { // Yes, note it might not always arrive directly at the end. When (Audio) Clip length is shortened,
			// the lastProcessedPos is altered, but it could be that many swung ticks have actually passed since we last
			// processed, so there might be a big jump forward and we end up past the loop point.

			lastProcessedPos -= loopLength();
			repeatCount++;

			if (sequenceDirectionMode == SequenceDirection::PINGPONG) {
				// Normally we'll have hit the exact loop point, meaning lastProcessedPos will have wrapped to 0, above.
				// But just in case we went further, and need to wrap back to somewhere nearish the right-hand edge of
				// the Clip...
				if (lastProcessedPos > 0) {
					lastProcessedPos = loopLength() - lastProcessedPos;
				}
				currentlyPlayingReversed = !currentlyPlayingReversed;
				pingpongOccurred(modelStack);
				didPingpong = true;
			}
			ticksTilEnd += loopLength(); // Yes, we might not be right at the loop point - see comment above.
		}
	}

	if (paramManager.mightContainAutomation()) {
		ModelStackWithThreeMainThings* modelStackWithThreeMainThings =
		    modelStack->addOtherTwoThingsButNoNoteRow(deluge::model::owner_of(*output), &paramManager);

		if (didPingpong) {
			paramManager.notifyPingpongOccurred(modelStackWithThreeMainThings);
		}

		bool mayInterpolate = (output->type != OutputType::MIDI_OUT && output->type != OutputType::CV);
		paramManager.processCurrentPos(modelStackWithThreeMainThings, ticksSinceLast, currentlyPlayingReversed,
		                               didPingpong, mayInterpolate);
		if (paramManager.ticksTilNextEvent < playbackHandler.swungTicksTilNextEvent) {
			playbackHandler.swungTicksTilNextEvent = paramManager.ticksTilNextEvent;
		}
	}

	// At least make sure we come back at the end of this Clip
	if (ticksTilEnd < playbackHandler.swungTicksTilNextEvent) {
		playbackHandler.swungTicksTilNextEvent = ticksTilEnd;
	}
}

Error Clip::appendClip(ModelStackWithTimelineCounter* /*thisModelStack*/,
                       ModelStackWithTimelineCounter* otherModelStack) {
	Clip* otherClip = (Clip*)otherModelStack->getTimelineCounter();
	setLoopLength(loopLength() + otherClip->loopLength());

	return Error::NONE;
}

RepeatArgs Clip::repeatArgs(const Clip& otherClip, int32_t offset) {
	bool pingpongingGenerally = (otherClip.sequenceDirectionMode == SequenceDirection::PINGPONG);

	bool shouldReverseThisRepeat = (pingpongingGenerally && (((uint32_t)offset / (uint32_t)otherClip.loopLength()) & 1))
	                               || (otherClip.sequenceDirectionMode == SequenceDirection::REVERSE);

	return {.offset = offset,
	        .reverseThisRepeatWithLength = shouldReverseThisRepeat ? otherClip.loopLength() : 0,
	        .pingpongingGenerally = pingpongingGenerally};
}

// Accepts any pos >= -length.
// Virtual function - gets extended by both InstrumentClip and AudioClip. They both invoke this,
// and are also required to call setPosForParamManagers() or do something equivalent - and that "something equivalent"
// allows InstrumentClip to save time by iterating through NoteRows only once.
void Clip::setPos(ModelStackWithTimelineCounter* modelStack, int32_t newPos, bool useActualPosForParamManagers) {
	deluge::playback::notePositionWrite();

	// It's a bit complex and maybe not the best way for stuff to work, but newPos may be negative because
	// Session::armClipToStartOrSoloUsingQuantization() subtracts
	// playbackHandler.getNumSwungTicksInSinceLastActionedSwungTick() from it. And this bit of old code here deals with
	// that.
	if (newPos < 0) {
		newPos += loopLength();
		repeatCount = -1;
	}

	else {
		repeatCount = (uint32_t)newPos / (uint32_t)loopLength();
		newPos -= repeatCount * loopLength();
	}

	currentlyPlayingReversed =
	    (sequenceDirectionMode == SequenceDirection::REVERSE // Syncing pingponging with repeatCount is particularly
	                                                         // important for when resuming after
	     || (sequenceDirectionMode == SequenceDirection::PINGPONG
	         && (repeatCount & 1))); // recording a clone of this Clip from session to arranger.

	if (currentlyPlayingReversed) {
		if (newPos) {
			newPos = loopLength() - newPos;
		}
		else {
			repeatCount--; // Cos it's going to get incremented as a side effect of reversed clips starting at pos 0
			               // after which they'll immediately wrap
		}
	}

	lastProcessedPos = newPos;

	expectEvent(); // Remember, this is a virtual function call - extended in InstrumentClip
}

// Returns whether it was actually begun
bool Clip::opportunityToBeginSessionLinearRecording(ModelStackWithTimelineCounter* modelStack, bool* newOutputCreated,
                                                    int32_t buttonPressLatency) {

	*newOutputCreated = false;

	if (playbackHandler.recording != RecordingMode::OFF && wantsToBeginLinearRecording(modelStack->song)) {

		// Allow addition to existing Action - one might have already been created because
		// note recorded slightly early just before end of count-in
		Action* action = actionLogger.getNewAction(ActionType::RECORD, ActionAddition::ALLOWED);

		if (isPendingOverdub) {
			*newOutputCreated = cloneOutput(modelStack);

			if (action != nullptr) {
				action->recordClipExistenceChange(modelStack->song, &modelStack->song->live.clips.session_clips, this,
				                                  ExistenceChangeType::CREATE);

				if (*newOutputCreated) {
					void* consMemory = deluge::memory::alloc_sdram(sizeof(ConsequenceOutputExistence));
					if (consMemory != nullptr) {
						auto* cons = new (consMemory) ConsequenceOutputExistence(output, ExistenceChangeType::CREATE);
						action->addConsequence(cons);
					}
					else {
						actionLogger.note_record_failed();
					}
				}
			}
		}
		else {
			if (action != nullptr) {
				void* consMemory = deluge::memory::alloc_sdram(sizeof(ConsequenceClipBeginLinearRecord));
				if (consMemory != nullptr) {
					auto* cons = new (consMemory) ConsequenceClipBeginLinearRecord(this);
					action->addConsequence(cons);
				}
				else {
					actionLogger.note_record_failed();
				}
			}
		}

		originalLength = loopLength();
		isPendingOverdub = false;

		Error error = beginLinearRecording(modelStack, buttonPressLatency);
		if (error != Error::NONE) {
			deluge::base::notify::notice(error);
			return false;
		}

		if (action != nullptr) {
			actionLogger.updateAction(action); // Needed for vertical scroll reasons
		}

		return true;
	}
	return false;
}

void Clip::setPosForParamManagers(ModelStackWithTimelineCounter* modelStack, bool useLivePos) {

	if (paramManager.containsAnyParamCollectionsIncludingExpression()) {
		uint32_t pos = useLivePos ? getLivePos() : lastProcessedPos;
		ModelStackWithThreeMainThings* modelStackWithThreeMainThings =
		    modelStack->addOtherTwoThingsButNoNoteRow(deluge::model::owner_of(*output), &paramManager);
		paramManager.setPlayPos(pos, modelStackWithThreeMainThings, currentlyPlayingReversed);
	}
}

Clip* Clip::getClipToRecordTo() {
	if (output->getActiveClip() && output->getActiveClip()->beingRecordedFromClip == this) {
		return output->getActiveClip();
	}
	else {
		return this;
	}
}

// Grabs automated values from current play-pos. To be called after a possible big change made to automation data, e.g.
// after an undo. This is only to be called if playbackHandler.isEitherClockActive().
void Clip::reGetParameterAutomation(ModelStackWithTimelineCounter* modelStack) {

	if (!isActiveOnOutput()) {
		return; // Definitely don't do this if we're not an active Clip!
	}

	if (paramManager.containsAnyParamCollectionsIncludingExpression()) {
		uint32_t actualPos = getLivePos();

		ModelStackWithThreeMainThings* modelStackWithThreeMainThings =
		    modelStack->addOtherTwoThingsButNoNoteRow(deluge::model::owner_of(*output), &paramManager);
		paramManager.setPlayPos(actualPos, modelStackWithThreeMainThings, currentlyPlayingReversed);
	}
}

// This gets called on the "unique" copy of the original Clip
Error Clip::resumeOriginalClipFromThisClone(ModelStackWithTimelineCounter* modelStackOriginal,
                                            ModelStackWithTimelineCounter* modelStackClone) {
	// The original takes back over: its position, the voices and the output's active clip change together, with the
	// render held off.
	deluge::playback::MoveSection section{"Clip::resumeOriginalClipFromThisClone"};

	// Take back control!
	activeIfNoSolo = false;
	beingRecordedFromClip = nullptr; // This now just gets set by endInstancesOfActiveClips()

	Clip* originalClip = (Clip*)modelStackOriginal->getTimelineCounter();
	originalClip->activeIfNoSolo =
	    true; // Must set this before calling setPos, otherwise, ParamManagers won't know to expectEvent()

	// Deliberately leave lastProcessedPos as a pos potentially far beyond the length of the original Clip. setPos()
	// will see this and wrap the position itself - including for individual NoteRows with independent length.
	originalClip->setPos(modelStackOriginal, lastProcessedPos, true);

	transferVoicesToOriginalClipFromThisClone(modelStackOriginal, modelStackClone);

	expectNoFurtherTicks(modelStackClone->song, false);

	originalClip->resumePlayback(modelStackClone, false);

	output->setActiveClip(modelStackOriginal, PgmChangeSend::NEVER);

	return Error::NONE;
}

bool Clip::deleteSoundsWhichWontSound(Song* song) {
	return (output->isSkippingRendering() && !song->isClipActive(this) && !view.knobsOnClip(*song, *this)
	        && this != song->live.sync_scaling_clip);
}

void Clip::beginInstance(Song* song, int32_t arrangementRecordPos) {

	int32_t clipInstanceI = std::ssize(output->clipInstances);
	ClipInstance* clipInstance;

	// If there's a previous instance, make sure it doesn't cut into the new one. This is only actually necessary if
	// doing a "late start"
	if (clipInstanceI) {
		clipInstance = &output->clipInstances[clipInstanceI - 1];
		int32_t maxLength = arrangementRecordPos - clipInstance->pos;

		if (maxLength <= 0) { // Shouldn't normally go below 0...
			// This can run on the render (arrangement recording's ticks). There, deletingClipInstanceForClip() would
			// freeze with E473: with no action it discards the undo logs and deletes the clip at once, and both hand
			// clips to AudioEngine::retire(), which only the interaction tier may call. Believed unreachable: it needs
			// the output's last instance to start at or after the record position, and arrangement recording clears
			// the instances from that position on before it begins a new one.
			const int32_t numInstancesBefore = std::ssize(output->clipInstances);
			song->deletingClipInstanceForClip(output, clipInstance->clip, nullptr, false); // Calls audio routine...
			clipInstanceI--;
			// For an arrangement-only clip that deletes the clip and its instances with it, and may free the array,
			// so the pointer taken above is not used again: the slot is reused if it is still there, and otherwise a
			// new instance goes in at its sorted position.
			if (std::ssize(output->clipInstances) == numInstancesBefore) {
				clipInstance = &output->clipInstances[clipInstanceI];
				goto setupClipInstance;
			}
			if (auto inserted = output->clipInstances.insertSorted(arrangementRecordPos)) {
				clipInstance = &output->clipInstances[*inserted];
				goto setupClipInstance;
			}
			return;
		}
		else {
			if (clipInstance->length > maxLength) {
				clipInstance->length = maxLength;
				deluge::bridge::mark_topology_dirty();
			}
		}
	}

	if (output->clipInstances.insertAt(clipInstanceI)) {
		clipInstance = &output->clipInstances[clipInstanceI];
setupClipInstance:
		clipInstance->clip = this;
		clipInstance->length = loopLength();
		clipInstance->pos = arrangementRecordPos;
		deluge::bridge::mark_topology_dirty();
	}
}

void Clip::endInstance(int32_t arrangementRecordPos, bool evenIfOtherClip) {
	int32_t clipInstanceI = output->clipInstances.firstAtOrAfter(arrangementRecordPos) - 1;
	if (clipInstanceI >= 0) {
		ClipInstance* clipInstance = &output->clipInstances[clipInstanceI];

		// evenIfOtherClip is an emergency hung over New Year's Day 2019 fix to the problem where this could get called
		// on the wrong Clip (same Instrument though) because getClipToRecordTo() returns wrong Clip because activeClip
		// has already been changed on Instrument because other Clip became it already in same launch.
		if (clipInstance->clip == this || evenIfOtherClip) {
			clipInstance->length = arrangementRecordPos - clipInstance->pos;
			deluge::bridge::mark_topology_dirty();
		}
	}

	beingRecordedFromClip = nullptr;
}

// Returns error code
// This whole function is virtual and overridden in (and sometimes called from) InstrumentClip, so don't worry about
// MIDI / CV cases - they're dealt with there
Error Clip::undoDetachmentFromOutput(ModelStackWithTimelineCounter* modelStack) {

	const deluge::model::LaneOwner owner = deluge::model::owner_of(*output);

	bool success = modelStack->song->live.param_backup.getPreferablyWithClip(*output, this, &paramManager);

	if (!success) {
		if (ALPHA_OR_BETA_VERSION) {
			FREEZE_WITH_ERROR("E245");
		}
		return Error::BUG;
	}

	ModelStackWithThreeMainThings* modelStackWithThreeMainThings =
	    modelStack->addOtherTwoThingsButNoNoteRow(owner, &paramManager);

	paramManager.trimToLength(loopLength(), modelStackWithThreeMainThings, nullptr, false);

	return Error::NONE;
}

// ----- TimelineCounter implementation -------

int32_t Clip::getLoopLength() const {
	// If being recorded, it's auto extending, so won't loop
	if (false && beingRecordedFromClip) {
		return 2147483647;

		// Or, normal case
	}
	else {
		return loopLength();
	}
}

bool Clip::isPlayingAutomationNow() const {
	return (currentSong->isClipActive(this)
	        || (beingRecordedFromClip && currentSong->isClipActive(beingRecordedFromClip)));
}

bool Clip::backtrackingCouldLoopBackToEnd() const {
	return (repeatCount > 0);
}

int32_t Clip::getPosAtWhichPlaybackWillCut(ModelStackWithTimelineCounter const* modelStack) const {
	return currentPlaybackMode->getPosAtWhichClipWillCut(modelStack);
}

void Clip::getSuggestedParamManager(Clip* newClip, ParamManagerForTimeline** suggestedParamManager, Sound* sound) {
	*suggestedParamManager = &newClip->paramManager;
}

TimelineCounter* Clip::getTimelineCounterToRecordTo() {
	return getClipToRecordTo();
}

void Clip::getActiveModControllable(ModelStackWithTimelineCounter* modelStack) {
	modelStack->addOtherTwoThingsButNoNoteRow(deluge::model::owner_of(*output), &paramManager);
}

void Clip::expectEvent() {
	playbackHandler.expectEvent();
}

// Returns false if can't because in card routine
// occupancyMask can be NULL
bool Clip::renderAsSingleRow(ModelStackWithTimelineCounter* modelStack, TimelineView* editorScreen, int32_t xScroll,
                             uint32_t xZoom, RGB* image, uint8_t occupancyMask[], bool addUndefinedArea,
                             int32_t noteRowIndexStart, int32_t noteRowIndexEnd, int32_t xStart, int32_t xEnd,
                             bool allowBlur, bool drawRepeats) {

	std::fill(&image[xStart], &image[xStart] + (xEnd - xStart), gui::colours::black);
	if (occupancyMask) {
		memset(&occupancyMask[xStart], 0, (xEnd - xStart));
	}

	return true;
}

void Clip::writeToFile(Serializer& writer, Song* song) {

	char const* xmlTag = getXMLTag();

	writer.writeOpeningTagBeginning(xmlTag, true);

	// Stable per-song id (see Clip::id). Written in the non-virtual wrapper so it's emitted exactly once for both clip
	// subtypes. Always set at construction, so no lazy mint here.
	writer.writeAttribute("id", id());

	writeDataToFile(writer, song);

	Clip::writeMidiCommandsToFile(writer, song);

	writer.writeClosingTag(xmlTag, true, true);
}

void Clip::writeDataToFile(Serializer& writer, Song* song) {

	writer.writeAttribute("isPlaying", activeIfNoSolo);
	writer.writeAttribute("isSoloing", soloingInSessionMode);
	writer.writeAttribute("isArmedForRecording", armedForRecording);
	writer.writeAttribute("length", loopLength());
	if (docClip_->sequence_direction != SequenceDirection::FORWARD) {
		writer.writeAttribute("sequenceDirection", deluge::project::to_string(docClip_->sequence_direction).data());
	}
	writer.writeAttribute("colourOffset", colourOffset());
	if (section() != 255) {
		writer.writeAttribute("section", section());
	}

	// writer.writeTag("activeModFunction", modKnobMode);

	if (getCurrentClip() == this) {
		if (getRootUI()->toClipMinder()) {
			writer.writeAttribute("beingEdited", 1);
		}
		else {
			writer.writeAttribute("selected", 1);
		}
	}
	if (song->project.transport.sync_scaling_clip_id == id()) {
		writer.writeAttribute("isSyncScaleClip", 1);
	}
	if (launchStyle() != LaunchStyle::DEFAULT) {
		writer.writeAttribute("launchStyle", deluge::project::to_string(launchStyle()).data());
	}
}

void Clip::writeMidiCommandsToFile(Serializer& writer, Song* song) {
	const deluge::project::Mapping* mute = song->project.mappings.find(deluge::project::ClipMuteTarget{id()});
	if (mute != nullptr) {
		deluge::bridge::write_command(writer, "muteMidiCommand", mute->source, MIDI_MESSAGE_NOTE);
	}
}

// Every base-clip tag -- the shell (id/section/colourOffset/launchStyle/length), the plain attributes +
// selection/sync hints, and the nested muteMidiCommand -- is read in Song::readClipsFromFile. Unrecognized tags in
// the subclass readFromFile loops fall straight through to reader.exitTag().

// Reads the pure per-type view-state from the clip's Value node: the fields below have no construction/song
// coupling, so readClipsFromFile calls this right after construction and the subclass readFromFile loops do not
// handle them. Base reads the fields shared by both clip types.
void Clip::readShellFromTree(const deluge::storage::Value& clipNode) {
	using deluge::storage::Value;
	if (const Value* n = clipNode.find("onAutomationInstrumentClipView")) {
		onAutomationClipView = stringToInt(n->str().c_str());
	}
	int32_t fileKind = 0;
	int32_t fileId = -1;
	if (const Value* n = clipNode.find(deluge::bridge::kSelectionIdAttribute)) {
		fileId = stringToInt(n->str().c_str());
	}
	if (const Value* n = clipNode.find(deluge::bridge::kSelectionKindAttribute)) {
		fileKind = stringToInt(n->str().c_str());
	}
	selectedParam = deluge::bridge::clipSelectionOfFile(fileKind, fileId);
	if (const Value* n = clipNode.find("lastSelectedParamShortcutX")) {
		lastSelectedParamShortcutX = stringToInt(n->str().c_str());
	}
	if (const Value* n = clipNode.find("lastSelectedParamShortcutY")) {
		lastSelectedParamShortcutY = stringToInt(n->str().c_str());
	}
	if (const Value* n = clipNode.find("lastSelectedParamArrayPosition")) {
		lastSelectedParamArrayPosition = stringToInt(n->str().c_str());
	}
}

void Clip::prepareForDestruction(ModelStackWithTimelineCounter* modelStack,
                                 InstrumentRemoval instrumentRemovalInstruction) {

	Output* oldOutput =
	    output; // There won't be an Instrument if the song is being deleted because it wasn't completely loaded

	modelStack->song->deleteBackedUpParamManagersForClip(this);

	if (output) {

		if (isActiveOnOutput() && playbackHandler.isEitherClockActive()) {
			expectNoFurtherTicks(modelStack->song); // Still necessary? Actually maybe... I can see that this would at
			                                        // least cause an AudioClip to abortRecording()...
		}

		detachFromOutput(modelStack, false);
	}

	if (oldOutput) { // One case where there won't be an Output is if the song is being deleted because it wasn't able
		             // to be completely loaded

		if (instrumentRemovalInstruction == InstrumentRemoval::DELETE_OR_HIBERNATE_IF_UNUSED) {
			modelStack->song->deleteOrHibernateOutputIfNoClips(oldOutput);
		}

		else if (instrumentRemovalInstruction == InstrumentRemoval::DELETE) {
			modelStack->song->deleteOutputThatIsInMainList(oldOutput);
		}
	}
}

void Clip::notify_content_changed() {
	using namespace deluge::base::notify;
	const int32_t i = currentSong ? currentSong->live.clips.session_clips.getIndexForClip(this) : -1;
	if (i >= 0) {
		raise_clip(Dirty::ClipContent, static_cast<uint16_t>(i));
	}
	else {
		// Arrangement-only (or not-yet-added) clip: no session index to name, so the coarse bit.
		raise(Dirty::ClipContent);
	}
}

// Virtual function, extended by InstrumentClip.
void Clip::posReachedEnd(ModelStackWithTimelineCounter* modelStack) {
	// If linear recording (which means it must be a loop / session playback if we reached the end)
	if (getCurrentlyRecordingLinearly()) {

		// If they exited recording mode (as in the illuminated RECORD button), don't auto extend
		if (playbackHandler.recording == RecordingMode::OFF) {
			finishLinearRecording(modelStack);
		}

		// Otherwise, do auto extend
		else {
			int32_t oldLength = loopLength();

			setLoopLength(loopLength() + originalLength);

			// Whichever view is showing this Clip needs to re-render, not just SessionView - e.g. in a clip view, the
			// area drawn as being past the end of the Clip just shrank.
			notify_content_changed();

			// For InstrumentClips only, we record and make undoable the length-change here. For AudioClips, on the
			// other hand, it happens in one go at the end of the recording - because for those, if recording is aborted
			// part-way, the whole Clip is deleted. But, don't do this if this Clips still would get deleted as an
			// "abandoned overdub" (meaning it has no notes), cos if that happened, we definitely don't want to have a
			// consequence - pointer pointing to it!
			if (true || type != ClipType::AUDIO) {
				D_PRINTLN("getting new action");
				Action* action = actionLogger.getNewAction(ActionType::RECORD, ActionAddition::ALLOWED);
				if (action) {
					action->recordClipLengthChange(this, oldLength);
				}
			}
		}
	}
}

// Caller must call resumePlayback on this Clip, unless you have a good reason not to.
void Clip::lengthChanged(ModelStackWithTimelineCounter* modelStack, int32_t oldLength, Action* action) {

	if (loopLength() < oldLength) {
		if (paramManager.containsAnyParamCollectionsIncludingExpression()) {
			ModelStackWithThreeMainThings* modelStackWithThreeMainThings =
			    modelStack->addOtherTwoThingsButNoNoteRow(deluge::model::owner_of(*output), &paramManager);
			paramManager.trimToLength(loopLength(), modelStackWithThreeMainThings, action);
		}

		// If current pos is after the new length, have to wrap that!
		if (playbackHandler.isEitherClockActive() && modelStack->song->isClipActive(this)) {
			if (lastProcessedPos >= loopLength()) {
				int32_t extraLengthsDone = (uint32_t)lastProcessedPos / (uint32_t)loopLength();
				lastProcessedPos -= loopLength() * extraLengthsDone;
				repeatCount += extraLengthsDone;
			}
			expectEvent();
		}
	}
}

// occupancyMask now optional
void Clip::drawUndefinedArea(int32_t xScroll, uint32_t xZoom, int32_t lengthToDisplay, RGB* rowImage,
                             uint8_t occupancyMask[], int32_t imageWidth, TimelineView* timelineView,
                             bool tripletsOnHere) {
	// If the visible pane extends beyond the end of the Clip, draw it as grey
	int32_t greyStart = timelineView->getSquareFromPos(lengthToDisplay - 1, nullptr, xScroll, xZoom) + 1;

	if (greyStart < 0) {
		greyStart = 0; // This actually happened in a song of Marek's, due to another bug, but best to check for this
	}

	if (greyStart < imageWidth) {
		std::fill(rowImage + greyStart, rowImage + greyStart + (imageWidth - greyStart), deluge::gui::colours::grey);
		if (occupancyMask) {
			memset(occupancyMask + greyStart, 64, imageWidth - greyStart);
		}
	}

	if (tripletsOnHere && timelineView->supportsTriplets()) {
		for (int32_t xDisplay = 0; xDisplay < imageWidth; xDisplay++) {
			if (!timelineView->isSquareDefined(xDisplay, xScroll, xZoom)) {
				rowImage[xDisplay] = deluge::gui::colours::grey;

				if (occupancyMask) {
					occupancyMask[xDisplay] = 64;
				}
			}
		}
	}
}

void Clip::outputChanged(ModelStackWithTimelineCounter* modelStack, Output* newOutput) {

	// If we're currently playing and this Clip is active, we need to make it the Instrument's activeClip
	if (playbackHandler.playbackState && modelStack->song->isClipActive(this)) {
yesMakeItActive:
		newOutput->setActiveClip(modelStack);
	}

	else {
		// In any case, we want the newInstrument to have an activeClip, and if it doesn't yet have one, the supplied
		// Clip makes a perfect candidate
		if (!newOutput->getActiveClip()) {
			goto yesMakeItActive;
		}
	}
}

// Obviously don't call this for MIDI clips!
Error Clip::solicitParamManager(Song* song, ParamManager* newParamManager, Clip* favourClipForCloningParamManager) {

	// Occasionally, like for AudioClips changing their Output, they will actually have a paramManager already, so
	// everything's fine and we can return
	if (paramManager.containsAnyMainParamCollections()) {
		return Error::NONE;
	}

	if (newParamManager) {
		paramManager.stealParamCollectionsFrom(newParamManager, true);
	}

	if (!paramManager.containsAnyMainParamCollections()) {

		const deluge::model::LaneOwner owner = deluge::model::owner_of(*output);

		// If they're offering a Clip to just clone the ParamManager from...
		if (favourClipForCloningParamManager) {

			// Let's first just see if there already was a *perfect* backed-up one for this *exact* Clip, that we could
			// just have. If so, great, we're done.
			if (song->live.param_backup.getForExactClip(*output, this, &paramManager)) {
trimFoundParamManager:
				alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
				ModelStackWithThreeMainThings* modelStackWithThreeMainThings =
				    setupModelStackWithThreeMainThingsButNoNoteRow(modelStackMemory, song, owner, this, &paramManager);
				paramManager.trimToLength(loopLength(), modelStackWithThreeMainThings, nullptr,
				                          false); // oldLength actually has no consequence anyway
				return Error::NONE;
			}

			// Ok, still here, let's do that cloning
			paramManager.cloneParamCollectionsFrom(&favourClipForCloningParamManager->paramManager, false, true);
			// That might not work if there was insufficient RAM - very unlikely - but we'll still try the other options
			// below
		}

		// If there wasn't one...
		if (!paramManager.containsAnyMainParamCollections()) {

			bool success = song->live.param_backup.getPreferablyWithClip(*output, this, &paramManager);

			if (success) {
				goto trimFoundParamManager;
			}

			// Still no ParamManager, so copy it from another Clip
			Clip* otherClip = song->getClipWithOutput(output, false, this); // Exclude self
			if (otherClip) {

				Error error = paramManager.cloneParamCollectionsFrom(&otherClip->paramManager, false, true);

				if (error != Error::NONE) {
					FREEZE_WITH_ERROR("E050");
					return error;
				}
			}
			// Unless I've done something wrong, there *has* to be another Clip if the Output didn't have a backed-up
			// ParamManager. But, just in case
			else {
				FREEZE_WITH_ERROR("E051");
				return Error::UNSPECIFIED;
			}
		}
	}

	return Error::NONE;
}

void Clip::clear(Action* action, ModelStackWithTimelineCounter* modelStack, bool clearAutomation,
                 bool clearSequenceAndMPE) {
	// the following code iterates through all param collections and clears automation and MPE separately
	// automation only gets cleared if clearAutomation is true
	// MPE only gets cleared if clearSequenceAndMPE is true
	ModelStackWithThreeMainThings* modelStackWithThreeMainThings =
	    modelStack->addOtherTwoThingsButNoNoteRow(deluge::model::owner_of(*output), &paramManager);

	if (paramManager.containsAnyParamCollectionsIncludingExpression()) {
		ParamCollectionSummary* summary = paramManager.summaries;

		int32_t i = 0;

		while (summary->paramCollection) {

			ModelStackWithParamCollection* modelStackWithParamCollection =
			    modelStackWithThreeMainThings->addParamCollection(summary->paramCollection, summary);

			// Special case for MPE only - not even "mono" / Clip-level expression.
			if (i == paramManager.getExpressionParamSetOffset()) {
				if (clearSequenceAndMPE) {
					((ExpressionParamSet*)summary->paramCollection)
					    ->deleteAllAutomation(action, modelStackWithParamCollection);
				}
			}

			// Normal case (non MPE automation)
			else {
				if (clearAutomation) {
					summary->paramCollection->deleteAllAutomation(action, modelStackWithParamCollection);
				}
			}
			summary++;
			i++;
		}
	}
}

Error Clip::beginLinearRecording(ModelStackWithTimelineCounter* modelStack, int32_t buttonPressLatency) {

	// if we're not in a clip level view, set to the clip that's starting linear recording
	// todo: this should probably only happen if a single clip is recording linearly, but that's not tracked
	if (!getRootUI() || !getRootUI()->toClipMinder()) {
		modelStack->song->setCurrentClip(this);
	}
	return Error::NONE;
}

bool Clip::wantsToBeginLinearRecording(Song* song) {
	return (armedForRecording && song->live.sync_scaling_clip != this);
}

void Clip::setSequenceDirectionMode(ModelStackWithTimelineCounter* modelStack, SequenceDirection newMode) {
	// The direction and position the render's tick reads, and the resume from them, with the render held off
	deluge::playback::MoveSection section{"Clip::setSequenceDirectionMode"};
	bool reversedBefore = currentlyPlayingReversed;
	setSequenceDirectionModeRaw(newMode);

	if (newMode != SequenceDirection::PINGPONG) {
		currentlyPlayingReversed = (newMode == SequenceDirection::REVERSE);

		if (reversedBefore != currentlyPlayingReversed) {
			lastProcessedPos = loopLength() - lastProcessedPos;
			if (playbackHandler.isEitherClockActive() && modelStack->song->isClipActive(this)) {
				resumePlayback(modelStack, true);
			}
		}
	}
}

int32_t Clip::getMaxLength() {
	return loopLength();
}

bool Clip::possiblyCloneForArrangementRecording(ModelStackWithTimelineCounter* modelStack) {

	if (playbackHandler.recording == RecordingMode::ARRANGEMENT && playbackHandler.isEitherClockActive()
	    && !isArrangementOnlyClip() && modelStack->song->isClipActive(this)) {

		if (output->getActiveClip() && output->getActiveClip()->beingRecordedFromClip == this) {
			modelStack->setTimelineCounter(output->getActiveClip());
		}

		else {

			if (!modelStack->song->live.clips.arrangement_only_clips.reserveExtra(1)) {
				return false;
			}

			// Find the ClipInstance which we expect to have already been created
			int32_t clipInstanceI =
			    output->clipInstances.firstAtOrAfter(playbackHandler.getActualArrangementRecordPos() + 1) - 1;

			// If it can't be found (should be impossible), we'll just get out and leave everything the same, so at
			// least nothing will crash
			if (clipInstanceI < 0) {
				return false;
			}

			ClipInstance* clipInstance = &output->clipInstances[clipInstanceI];

			if (type == ClipType::AUDIO) {

				// So, we want to create a bunch of repeats. Often there'll be many at the start which just repeat with
				// untouched params, so that can all be one ClipInstance

				if (repeatCount >= 1) {

					int32_t oldClipInstancePos = clipInstance->pos;

					clipInstance->length = repeatCount * loopLength();

					// And then we'll need a new ClipInstance for this new instance that we're gonna record some
					// automation on
					clipInstanceI++;

					Error error = deluge::error_of(output->clipInstances.insertAt(clipInstanceI));
					if (error != Error::NONE) {
						return false;
					}

					clipInstance = &output->clipInstances[clipInstanceI];

					clipInstance->pos = oldClipInstancePos + repeatCount * loopLength();
					deluge::bridge::mark_topology_dirty();
				}
			}

			Error error = clone(modelStack, true); // Puts the cloned Clip into the modelStack. Flattens reversing.
			if (error != Error::NONE) {
				return false;
			}

			Clip* newClip = (Clip*)modelStack->getTimelineCounter();

			newClip->setSection(255);

			int32_t newLength = loopLength();

			if (type == ClipType::INSTRUMENT) {
				newLength *= (repeatCount + 1);
				// Yes, call this even if length is staying the same,  because there might be shorter NoteRows.
				newClip->increaseLengthWithRepeats(modelStack, newLength, IndependentNoteRowLengthIncrease::ROUND_UP,
				                                   true);
				// The take's automation covers its length; each repeat its loop end appends is appended to it at the
				// next commit (deluge::modulation::catchUpArrangementTakes())
				auto* take = static_cast<InstrumentClip*>(newClip);
				take->repeats.paramLength = newClip->loopLength();
				for (NoteRow& row : take->noteRows) {
					row.repeats.paramLength = row.loopLengthIfIndependent();
				}
				take->repeats.source.store(static_cast<InstrumentClip*>(this), std::memory_order_release);
			}

			// Add to Song
			(void)modelStack->song->live.clips.arrangement_only_clips.insertClipAt(newClip, 0); // Can't fail

			// The clone takes over from here: where this clip has played to, the clip instance, the voice and the
			// output's active clip change together, with the render held off.
			deluge::playback::MoveSection section{"Clip::possiblyCloneForArrangementRecording"};

			expectNoFurtherTicks(modelStack->song, false); // Don't sound

			clipInstance->clip = newClip;
			clipInstance->length = newLength;
			deluge::bridge::mark_topology_dirty();

			newClip->activeIfNoSolo =
			    true; // Must set this before calling setPos, otherwise, ParamManagers won't know to expectEvent()

			// Sort out new play-pos. Must "flatten" reversing.
			int32_t newPlayPos = lastProcessedPos;
			if (currentlyPlayingReversed) {
				newPlayPos = -newPlayPos;
				if (newPlayPos < 0) {
					newPlayPos += loopLength();
				}
			}
			if (type == ClipType::INSTRUMENT) {
				newPlayPos += repeatCount * loopLength();
			}
			newClip->setPos(modelStack, newPlayPos, true);
			newClip->resumePlayback(modelStack, false); // Don't sound

			if (type == ClipType::AUDIO) {
				((AudioClip*)newClip)->voiceSample = ((AudioClip*)this)->voiceSample;
				((AudioClip*)this)->voiceSample = nullptr;
			}

			newClip->activeIfNoSolo = false; // And now, we want it to actually be false
			newClip->beingRecordedFromClip = this;
			output->setActiveClip(modelStack, PgmChangeSend::NEVER);
		}

		return true;
	}

	return false;
}

void Clip::incrementPos(ModelStackWithTimelineCounter* modelStack, int32_t numTicks) {
	if (currentlyPlayingReversed) {
		numTicks = -numTicks;
	}
	lastProcessedPos += numTicks;
}
void Clip::setupOverdubInPlace(OverDubType type) {
	originalLength = loopLength();
	armState = ArmState::ON_TO_RECORD;
	// This is used to indicate a cloned overdub clip that doesn't have anything in it, not overdub in place
	isPendingOverdub = false;
	overdubNature = type;
}
