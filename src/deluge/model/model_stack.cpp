/*
 * Copyright © 2020-2023 Synthstrom Audible Limited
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

#include "model/model_stack.h"
#include "definitions_cxx.hpp"
#include "model/clip/instrument_clip.h"
#include "model/instrument/kit.h"
#include "model/instrument/non_audio_instrument.h"
#include "model/lane_owner.h"
#include "model/note/note_row.h"
#include "model/output.h"
#include "model/song/song.h"
#include "modulation/params/param.h"
#include "playback/mode/playback_mode.h"
#include "playback/mode/session.h"
#include "playback/playback_handler.h"
#include "processing/audio_output.h"
#include "processing/players/clip_player.h"
#include "processing/players/param_reads.h"
#include "processing/sound/sound.h"
#include "processing/sound/sound_drum.h"

import std.compat;
import deluge.base.contract;

using namespace deluge::site::literals;

using namespace deluge::modulation::params;

namespace {
/// [render] Where the kit row @p stack names by its slot alone stands: the render plays the kit's rows as published, so
/// its stacks name no model row (noteRowId is the row's slot). None for any other stack.
/// The stack's getters ask on every row's every step: what no kit row's stack can be is answered inline.
[[gnu::always_inline]] inline std::optional<deluge::players::SlotPlay>
slot_play_of(const ModelStackWithNoteRow& stack) {
	if (stack.getNoteRowAllowNull() != nullptr || !stack.timelineCounterIsSet()) {
		return std::nullopt;
	}
	const auto* clip = static_cast<const InstrumentClip*>(stack.getTimelineCounterAllowNull());
	if (clip->output == nullptr || clip->output->type != OutputType::KIT || clip->type != ClipType::INSTRUMENT
	    || !clip->player().plays_published()) {
		return std::nullopt;
	}
	return clip->player().slot_play(stack.noteRowId);
}
} // namespace

// Takes the NoteRow's *index*, not id!
// NoteRow must have a paramManager.
ModelStackWithThreeMainThings* ModelStackWithTimelineCounter::addNoteRowAndExtraStuff(int32_t noteRowIndex,
                                                                                      NoteRow* newNoteRow) const {

	deluge::contract::check(newNoteRow->params().containsAnyParamCollectionsIncludingExpression(), "E389"_f);

	ModelStackWithThreeMainThings* toReturn = (ModelStackWithThreeMainThings*)this;

	InstrumentClip* clip = (InstrumentClip*)getTimelineCounter();
	Output* output = clip->output;
	bool isKit = (output->type == OutputType::KIT);
	toReturn->noteRowId = isKit ? noteRowIndex : newNoteRow->heard_y();
	toReturn->setNoteRow(newNoteRow);
	const deluge::model::LaneOwner owner =
	    (isKit && newNoteRow->drum) ? deluge::model::owner_of(*newNoteRow->drum) : deluge::model::owner_of(*output);
	toReturn->owner = owner;
	toReturn->paramManager = &newNoteRow->params();
	return toReturn;
}

// This could set a NULL NoteRow if it's not found. This would hopefully get picked up on call to getNoteRow(), which
// checks.
ModelStackWithNoteRow* ModelStackWithNoteRowId::automaticallyAddNoteRowFromId() const {
	InstrumentClip* clip = (InstrumentClip*)getTimelineCounter();
	NoteRow* noteRow = clip->getNoteRowFromId(noteRowId);

	ModelStackWithNoteRow* toReturn = (ModelStackWithNoteRow*)this;
	toReturn->setNoteRow(noteRow);
	return toReturn;
}

bool ModelStackWithNoteRow::isCurrentlyPlayingReversed() const {
	if (const std::optional<deluge::players::SlotPlay> slot = slot_play_of(*this)) {
		return slot->reversed;
	}
	// Under a few different conditions, we just use the Song's or the parent Clip's reversing status.
	if (!noteRow
	    || (noteRow->heard_direction() == SequenceDirection::OBEY_PARENT
	        && (!noteRow->heard_loop_length()
	            || getTimelineCounter()->sequenceDirectionMode != SequenceDirection::PINGPONG))) {
		return getTimelineCounter()->currentlyPlayingReversed;
	}

	// Otherwise, we use the NoteRow's local one.
	else {
		return deluge::players::row_play_view(*static_cast<const InstrumentClip*>(getTimelineCounter()), *noteRow)
		    .reversed;
	}
}

int32_t ModelStackWithNoteRow::getLoopLength() const {
	if (noteRow && noteRow->heard_loop_length()) {
		return noteRow->heard_loop_length();
	}
	if (const std::optional<deluge::players::SlotPlay> slot = slot_play_of(*this)) {
		return slot->length;
	}
	else {
		return getTimelineCounter()->getLoopLength();
	}
}

int32_t ModelStackWithNoteRow::getLastProcessedPos() const {
	if (const std::optional<deluge::players::SlotPlay> slot = slot_play_of(*this); slot && slot->independent) {
		return slot->pos;
	}

	if (noteRow && noteRow->hasIndependentPlayPos()) {
		return deluge::players::row_play_view(*static_cast<const InstrumentClip*>(getTimelineCounter()), *noteRow).pos;
		// I have a feeling I should sort of be taking noteRowsNumTicksBehindClip into account here - but I know it's
		// usually zero when this gets called, and perhaps the other times I want to ignore it? Should probably
		// investigate further.
	}
	else {
		return getTimelineCounter()->getLastProcessedPos();
	}
}

int32_t ModelStackWithNoteRow::getRepeatCount() const {
	if (const std::optional<deluge::players::SlotPlay> slot = slot_play_of(*this); slot && slot->independent) {
		return slot->repeat_count;
	}
	if (noteRow && noteRow->hasIndependentPlayPos()) {
		return deluge::players::row_play_view(*static_cast<const InstrumentClip*>(getTimelineCounter()), *noteRow)
		    .repeat_count;
	}
	else {
		return ((Clip*)getTimelineCounter())->repeatCount;
	}
}

// That's *cut* - as in, cut out abruptly. If it's looping, and the user isn't stopping it, that's not a cut.
// A cut could be if the Session-Clip is armed to stop, or if we're getting to the end of a instance in Arranger
int32_t ModelStackWithNoteRow::getPosAtWhichPlaybackWillCut() const {
	const std::optional<deluge::players::SlotPlay> slot = slot_play_of(*this);
	if ((noteRow && noteRow->hasIndependentPlayPos()) || (slot && slot->independent)) {
		if (currentPlaybackMode == &session) {

			// Might need Arrangement-recording logic here, like in Session::getPosAtWhichClipWillCut()...
			// FYI that function's code basically mirrors this one - you should look at them together.

			bool reversed = isCurrentlyPlayingReversed();

			int32_t cutPos;

			if (session.willClipContinuePlayingAtEnd(toWithTimelineCounter())) {
				cutPos = reversed ? (-2147483648) : 2147483647; // If it's gonna loop, it's not gonna cut
			}

			else {
				int32_t ticksTilLaunchEvent =
				    session.launchEventAtSwungTickCount - playbackHandler.lastSwungTickActioned;
				if (reversed) {
					ticksTilLaunchEvent = -ticksTilLaunchEvent;
				}
				cutPos =
				    getLastProcessedPos()
				    + ticksTilLaunchEvent; // Might return a pos beyond the loop length - maybe that's what we want?
			}

			// If pingponging, that's actually going to get referred to as a cut.
			const SequenceDirection direction =
			    noteRow != nullptr ? noteRow->getEffectiveSequenceDirectionMode(this) : slot->direction;
			if (direction == SequenceDirection::PINGPONG) {
				if (reversed) {
					if (cutPos < 0) {
						cutPos = getLastProcessedPos()
						             ? 0
						             : -getLoopLength(); // Check we're not right at pos 0, as we briefly will be when
						                                 // we pingpong at the right-hand end of the Clip/etc.
					}
				}
				else {
					int32_t loopLength = getLoopLength();
					if (cutPos > loopLength) {
						cutPos = loopLength;
					}
				}
			}

			return cutPos;
		}
		else {
			// TODO: this
			return 2147483647;
		}
	}
	else {
		return getTimelineCounter()->getPosAtWhichPlaybackWillCut(toWithTimelineCounter());
	}
}

int32_t ModelStackWithNoteRow::getLivePos() const {
	if (const std::optional<deluge::players::SlotPlay> slot = slot_play_of(*this)) {
		return slot->live_pos;
	}
	if (noteRow) {
		return static_cast<InstrumentClip*>(getTimelineCounter())->player().live_pos(*this, *noteRow);
	}
	else {
		return getTimelineCounter()->getLivePos();
	}
}

// You must first be sure that noteRow is set, and has a ParamManager
ModelStackWithThreeMainThings* ModelStackWithNoteRow::addOtherTwoThingsAutomaticallyGivenNoteRow() const {
	ModelStackWithThreeMainThings* toReturn = (ModelStackWithThreeMainThings*)this;
	NoteRow* noteRowHere = getNoteRow();
	InstrumentClip* clip = (InstrumentClip*)getTimelineCounter();
	const deluge::model::LaneOwner owner = (clip->output->type == OutputType::KIT && noteRowHere->drum)
	                                           ? deluge::model::owner_of(*noteRowHere->drum)
	                                           : deluge::model::owner_of(*clip->output);
	toReturn->owner = owner;
	toReturn->paramManager = &noteRowHere->params();
	return toReturn;
}

bool ModelStackWithParamId::isParam(Kind kind, ParamType id) {
	return paramCollection && paramCollection->getParamKind() == kind && paramId == id;
}

bool ModelStackWithSoundFlags::checkSourceEverActiveDisregardingMissingSample(int32_t s) {
	int32_t flagValue = soundFlags[SOUND_FLAG_SOURCE_0_ACTIVE_DISREGARDING_MISSING_SAMPLE + s];
	if (flagValue == FLAG_TBD) {
		Sound& sound = deluge::model::sound_of(owner);
		const deluge::players::ManagerReads managerReads{*paramManager};
		flagValue = sound.isSourceActiveEverDisregardingMissingSample(s, sound.reads(managerReads));
		soundFlags[SOUND_FLAG_SOURCE_0_ACTIVE_DISREGARDING_MISSING_SAMPLE + s] = flagValue;
	}
	return flagValue;
}

bool ModelStackWithSoundFlags::checkSourceEverActive(int32_t s) {
	int32_t flagValue = soundFlags[SOUND_FLAG_SOURCE_0_ACTIVE + s];
	if (flagValue == FLAG_TBD) {
		flagValue = checkSourceEverActiveDisregardingMissingSample(s);
		if (flagValue) { // Does an &&
			Sound* sound = &deluge::model::sound_of(owner);
			flagValue = !sound->playsSlots()
			            || (sound->oscType(s) != OscType::Sample && sound->oscType(s) != OscType::Wavetable)
			            || sound->sourceResources[s].hasAtLeastOneAudioFileLoaded();
		}
		soundFlags[SOUND_FLAG_SOURCE_0_ACTIVE + s] = flagValue;
	}
	return flagValue;
}

void copyModelStack(void* newMemory, void const* oldMemory, int32_t size) {
	memcpy(newMemory, oldMemory, size);
}

ModelStackWithAutoParam* ModelStackWithThreeMainThings::getUnpatchedAutoParamFromId(int32_t newParamId) {
	ModelStackWithAutoParam* modelStackWithParam = nullptr;
	if (paramManager && paramManager->containsAnyParamCollectionsIncludingExpression()) {
		ParamCollectionSummary* summary = paramManager->getUnpatchedParamSetSummary();

		ModelStackWithParamId* modelStackWithParamId =
		    addParamCollectionAndId(summary->paramCollection, summary, newParamId);

		modelStackWithParam = summary->paramCollection->getAutoParamFromId(modelStackWithParamId, true);
	}
	return modelStackWithParam;
}

ModelStackWithAutoParam* ModelStackWithThreeMainThings::getArpAutoParamFromId(int32_t newParamId) {
	ParamCollectionSummary* summary = paramManager != nullptr ? paramManager->getArpParamSetSummary() : nullptr;
	if (summary == nullptr) {
		return nullptr;
	}
	ModelStackWithParamId* modelStackWithParamId =
	    addParamCollectionAndId(summary->paramCollection, summary, newParamId);
	return summary->paramCollection->getAutoParamFromId(modelStackWithParamId, true);
}

ModelStackWithAutoParam* ModelStackWithThreeMainThings::getPatchedAutoParamFromId(int32_t newParamId) {
	ModelStackWithAutoParam* modelStackWithParam = nullptr;
	if (paramManager && paramManager->containsAnyParamCollectionsIncludingExpression()) {
		ParamCollectionSummary* summary = paramManager->getPatchedParamSetSummary();

		ModelStackWithParamId* modelStackWithParamId =
		    addParamCollectionAndId(summary->paramCollection, summary, newParamId);

		modelStackWithParam = summary->paramCollection->getAutoParamFromId(modelStackWithParamId, true);
	}
	return modelStackWithParam;
}

ModelStackWithAutoParam* ModelStackWithThreeMainThings::getPatchCableAutoParamFromId(int32_t newParamId, bool forEdit) {
	ModelStackWithAutoParam* modelStackWithParam = nullptr;
	if (paramManager && paramManager->containsAnyParamCollectionsIncludingExpression()) {
		ParamCollectionSummary* summary = paramManager->getPatchCableSetSummary();

		ModelStackWithParamId* modelStackWithParamId =
		    addParamCollectionAndId(summary->paramCollection, summary, newParamId);

		modelStackWithParam = summary->paramCollection->getAutoParamFromId(modelStackWithParamId, forEdit);
	}
	return modelStackWithParam;
}

ModelStackWithAutoParam* ModelStackWithThreeMainThings::getExpressionAutoParamFromID(int32_t newParamId) {
	if (!paramManager || newParamId < 0 || newParamId >= kNumExpressionDimensions) {
		return addParamCollectionAndId(nullptr, nullptr, 0)->addAutoParam(nullptr); // "No param"
	}

	// Allowed to fail (no RAM), in which case there's no collection to look the param up in
	if (!paramManager->ensureExpressionParamSetExists()) {
		return addParamCollectionAndId(nullptr, nullptr, 0)->addAutoParam(nullptr); // "No param"
	}
	ParamCollectionSummary* summary = paramManager->getExpressionParamSetSummary();
	ModelStackWithParamId* modelStackWithParamId =
	    addParamCollectionAndId(summary->paramCollection, summary, newParamId);

	return summary->paramCollection->getAutoParamFromId(modelStackWithParamId, true);
}
