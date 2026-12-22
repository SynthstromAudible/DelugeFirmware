/*
 * Copyright © 2017-2023 Synthstrom Audible Limited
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

#include "model/action/action.h"
#include "model/edits/record_pairs.h"

#include "definitions.h"
#include "definitions_cxx.hpp"
#include "memory/general_memory_allocator.h"
#include "memory/heaps.h"
#include "model/action/action_logger.h"
#include "model/clip/audio_clip.h"
#include "model/clip/instrument_clip.h"
#include "model/consequence/consequence.h"
#include "model/consequence/consequence_audio_clip_set_sample.h"
#include "model/consequence/consequence_param_change.h"
#include "model/edits/lane_states.h"
#include "model/edits/param_address_for.h"
#include "model/edits/record_states.h"
#include "model/edits/take_facts.h"
#include "modulation/action/action_type.h"
#include "project/baselines.h"
#include "project/lane_write_scope.h"
#include "project/param_address.h"
#include "project/topology/ids.h"
#include "util/container/enum_to_string_map.hpp"
#include "util/exceptions.h"

#include "model/model_stack.h"
#include "model/project_bridge/lane_target.h"
#include "model/song/song.h"
#include "modulation/automation/record_events.h"
#include "processing/engines/audio_engine.h"
import std.compat;
import deluge.base.contract;

using namespace deluge::site::literals;

Action::Action(ActionType newActionType) {
	firstConsequence = nullptr;
	nextAction = nullptr;
	type = newActionType;
	openForAdditions = true;

	creationTime = AudioEngine::audioSampleTimer;
}

EnumStringMap<ActionType, 34> actionTypeMap{
    {{{ActionType::MISC, "misc"},
	  {ActionType::NOTE_EDIT, "note_edit"},
	  {ActionType::NOTE_TAIL_EXTEND, "note_tail_extend"},
	  {ActionType::CLIP_LENGTH_INCREASE, "clip_length_increase"},
	  {ActionType::CLIP_LENGTH_DECREASE, "clip_length_decrease"},
	  {ActionType::RECORD, "record"},
	  {ActionType::AUTOMATION_DELETE, "automation_delete"},
	  {ActionType::PARAM_UNAUTOMATED_VALUE_CHANGE, "param_unautomated_value_change"},
	  {ActionType::SWING_CHANGE, "swing_change"},
	  {ActionType::TEMPO_CHANGE, "tempo_change"},
	  {ActionType::CLIP_MULTIPLY, "clip_multiply"},
	  {ActionType::CLIP_CLEAR, "clip_clear"},
	  {ActionType::CLIP_DELETE, "clip_delete"},
	  {ActionType::NOTES_PASTE, "notes_paste"},
	  {ActionType::PATTERN_PASTE, "pattern_paste"},
	  {ActionType::AUTOMATION_PASTE, "automation_paste"},
	  {ActionType::CLIP_INSTANCE_EDIT, "clip_instance_edit"},
	  {ActionType::ARRANGEMENT_TIME_EXPAND, "arrangement_time_expand"},
	  {ActionType::ARRANGEMENT_TIME_CONTRACT, "arrangement_time_contract"},
	  {ActionType::ARRANGEMENT_CLEAR, "arrangement_clear"},
	  {ActionType::ARRANGEMENT_RECORD, "arrangement_record"},
	  {ActionType::CLIP_HORIZONTAL_SHIFT, "clip_horizontal_shift"},
	  {ActionType::NOTE_NUDGE, "note_nudge"},
	  {ActionType::NOTE_REPEAT_EDIT, "note_repeat_edit"},
	  {ActionType::EUCLIDEAN_NUM_EVENTS_EDIT, "euclidean_num_events_edit"},
	  {ActionType::NOTEROW_ROTATE, "noterow_rotate"},
	  {ActionType::NOTEROW_LENGTH_EDIT, "noterow_length_edit"},
	  {ActionType::NOTEROW_HORIZONTAL_SHIFT, "noterow_horizontal_shift"},
	  {ActionType::SCALE_CHANGE, "scale_change"},
	  {ActionType::MIDI_TRANSPOSE, "midi_transpose"},
	  {ActionType::KIT_ROW_EDIT, "kit_row_edit"},
	  {ActionType::CLIP_EDIT, "clip_edit"},
	  {ActionType::SETTING_EDIT, "setting_edit"},
	  {ActionType::TRACK_EDIT, "track_edit"}}}};

// Call this before the destructor!
void Action::prepareForDestruction(int32_t whichQueueActionIn, Song* song) {

	deleteAllConsequences(whichQueueActionIn, song, true);
}

void Action::deleteAllConsequences(int32_t whichQueueActionIn, Song* song, bool destructing) {
	Consequence* currentConsequence = firstConsequence;
	while (currentConsequence) {
		Consequence* toDelete = currentConsequence;
		currentConsequence = currentConsequence->next;
		toDelete->prepareForDestruction(whichQueueActionIn, song);
		toDelete->~Consequence();
		delugeDealloc(toDelete);
	}
	if (!destructing) {
		firstConsequence = nullptr;
	}
}

void Action::revert_early(Song& song) const {
	for (const Consequence* c = firstConsequence; c != nullptr; c = c->next) {
		c->revert_early(song);
	}
}

std::size_t Action::memory_bytes() const noexcept {
	std::size_t bytes = sizeof(Action);
	for (const Consequence* consequence = firstConsequence; consequence != nullptr; consequence = consequence->next) {
		bytes += consequence->memory_bytes();
	}
	return bytes + facts_.capacity() * sizeof(deluge::edits::TakeFact);
}

bool Action::add_fact(deluge::edits::TakeFact fact) noexcept {
	try {
		facts_.push_back(fact);
	} catch (...) {
		return false;
	}
	return true;
}

bool Action::add_fact_oldest(deluge::edits::TakeFact fact) noexcept {
	try {
		facts_.insert(facts_.begin(), fact);
	} catch (...) {
		return false;
	}
	return true;
}

std::optional<deluge::project::ClipId> Action::sole_take_began() const noexcept {
	if (firstConsequence != nullptr || facts_.size() != 1) {
		return std::nullopt;
	}
	const auto* take = std::get_if<deluge::edits::TakeBegan>(&facts_.front());
	return take != nullptr ? std::optional{take->clip} : std::nullopt;
}

void Action::take_facts_of(Action& newer) {
	facts_.insert(facts_.end(), newer.facts_.begin(), newer.facts_.end());
	newer.facts_.clear();
}

void Action::hand_facts(TimeType time, ::Song& song, bool before_records) {
	if (facts_.empty()) {
		return;
	}
	deluge::edits::TakeHandler* const handler = deluge::edits::take_handler();
	if (handler == nullptr) {
		deluge::contract::fail("E491"_f); // no app installed what a take's undo does
		return;
	}
	const bool undo = time == BEFORE;
	// A take's start is the step's oldest: undo reaches it last, redo first. The others are its newest
	const bool takes = undo != before_records;
	const auto hand = [&](deluge::edits::TakeFact& fact) {
		if (std::holds_alternative<deluge::edits::TakeBegan>(fact) != takes) {
			return;
		}
		if (undo) {
			handler->undo(song, fact);
		}
		else {
			handler->redo(song, fact);
		}
	};
	if (undo) {
		std::ranges::for_each(facts_ | std::views::reverse, hand);
	}
	else {
		std::ranges::for_each(facts_, hand);
	}
}

void Action::add_consequence(ConsequenceRecord record) {
	addConsequence(record.release());
}

void Action::add_consequence_oldest(ConsequenceRecord record) {
	Consequence* consequence = record.release();
	consequence->next = nullptr;
	Consequence** at = &firstConsequence;
	while (*at != nullptr) {
		at = &(*at)->next;
	}
	*at = consequence;
}

void Action::addConsequence(Consequence* consequence) {
	consequence->next = firstConsequence;
	firstConsequence = consequence;
}

Error Action::revert_refusal(Song& song) const {
	bool may_refuse = false;
	for (const Consequence* c = firstConsequence; c != nullptr && !may_refuse; c = c->next) {
		may_refuse = c->revert_may_refuse();
	}
	if (!may_refuse) {
		return Error::NONE;
	}
	try {
		// The baselines the step leaves, of the owners it touches: a record needing a slot another record frees fits
		// once both have gone back
		deluge::project::Baselines step_end;
		for (const Consequence* c = firstConsequence; c != nullptr; c = c->next) {
			c->revert_end_baselines(song.project.baselines, step_end);
		}
		// Judged in the order revert() takes them, each lane as the records before leave it
		deluge::edits::LaneStates lane_states;
		deluge::edits::RecordStates record_states;
		for (const uint8_t pass : {0, 1, 2}) {
			for (const Consequence* c = firstConsequence; c != nullptr; c = c->next) {
				if (c->revert_pass() != pass) {
					continue;
				}
				if (const Error error = c->revert_refusal(song, &step_end, &lane_states, &record_states);
				    error != Error::NONE) {
					return error;
				}
			}
		}
	} catch (deluge::exception&) {
		return Error::INSUFFICIENT_RAM; // no room to judge the step: it stays where it is
	}
	return Error::NONE;
}

// Returns error code
Error Action::revert(TimeType time, ModelStack* modelStack) {
	const deluge::project::LaneWriteScope scope{deluge::project::LaneWrite::Undo};
	Error error = Error::NONE;
	// Records freeing what others need (a route's slot) go first, records reading what the step's versions put back go
	// last, the rest between, each pass in the list's order. Which pass a record is in is read before any reverts: a
	// reverted record holds its way back, which may not free.
	hand_facts(time, *modelStack->song, true);
	std::array<bool, 3> passes{};
	for (Consequence* c = firstConsequence; c != nullptr; c = c->next) {
		c->reverts_in_pass = c->revert_pass();
		passes[c->reverts_in_pass] = true;
	}
	for (const uint8_t pass : {0, 1, 2}) {
		if (!passes[pass]) {
			continue;
		}
		for (Consequence* c = firstConsequence; c != nullptr; c = c->next) {
			// After an error it is too late to stop: call no more reverts. A lenient put-back carries on: what a
			// failing inverse would have put back stands
			if (error == Error::NONE && c->reverts_in_pass == pass) {
				const Error reverted = c->revert(time, modelStack);
				if (reverted != Error::NONE && deluge::edits::LenientPutBack::active()) {
					deluge::edits::LenientPutBack::note_stood();
				}
				else {
					error = reverted;
				}
			}
		}
	}

	Consequence* thisConsequence = firstConsequence;
	Consequence* newFirstConsequence = nullptr;
	while (thisConsequence) {
		Consequence* nextConsequence = thisConsequence->next;
		// Reverse the order, for next time we revert this, which will be in the other direction
		thisConsequence->next = newFirstConsequence;
		newFirstConsequence = thisConsequence;
		thisConsequence = nextConsequence;
	}
	firstConsequence = newFirstConsequence;
	if (error == Error::NONE) {
		hand_facts(time, *modelStack->song, false);
	}
	return error;
}

bool Action::containsConsequenceParamChange(const deluge::project::ParamAddress& address) {
	for (Consequence* c = firstConsequence; c != nullptr; c = c->next) {
		if (c->type == Consequence::PARAM_CHANGE && static_cast<ConsequenceParamChange*>(c)->address == address) {
			return true;
		}
	}
	return false;
}

void Action::recordParamChangeIfNotAlreadySnapshotted(ModelStackWithAutoParam const* modelStack, bool stealData) {
	recordParamChangeIfNotAlreadySnapshotted(deluge::bridge::target_of(*modelStack, std::nullopt), stealData);
}

void Action::recordParamChangeIfNotAlreadySnapshotted(const deluge::bridge::LaneTarget& lane, bool stealData) {
	const std::optional<deluge::project::ParamAddress> address = deluge::bridge::address_of(lane);
	if (!address) {
		return;
	}

	// If we already have a snapshot of this, we can get out.
	if (containsConsequenceParamChange(*address)) {

		// Except, if we were planning to steal the data, well we'd better pretend we've just done that by deleting it
		// instead.
		if (stealData) {
			deluge::bridge::doc_of(lane)->clear_nodes();
		}
		return;
	}

	recordParamChange(*address, lane, stealData);
}

void Action::recordParamChangeDefinitely(ModelStackWithAutoParam const* modelStack, bool stealData) {
	recordParamChangeDefinitely(deluge::bridge::target_of(*modelStack, std::nullopt), stealData);
}

void Action::recordParamChangeDefinitely(const deluge::bridge::LaneTarget& lane, bool stealData) {
	if (const std::optional<deluge::project::ParamAddress> address = deluge::bridge::address_of(lane)) {
		recordParamChange(*address, lane, stealData);
	}
}

void Action::recordParamChange(const deluge::project::ParamAddress& address, const deluge::bridge::LaneTarget& lane,
                               bool stealData) {
#if ALPHA_OR_BETA_VERSION
	if (deluge::memory::onRenderTier()) {
		++deluge::modulation::renderUndoCalls;
	}
#endif
	void* consMemory = deluge::memory::alloc_sdram(sizeof(ConsequenceParamChange));

	if (consMemory) {
		ConsequenceParamChange* newCons =
		    new (consMemory) ConsequenceParamChange(address, *lane.song, *deluge::bridge::doc_of(lane), stealData);
		addConsequence(newCons);
	}
	else {
		actionLogger.note_record_failed();
	}
}

// Call this *before* you change the Sample or its filePath
void Action::recordAudioClipSampleChange(AudioClip* clip) {
	// for some unknown reason this doesn't work on live looping?
	void* consMemory = deluge::memory::alloc_sdram(sizeof(ConsequenceAudioClipSetSample));
	if (consMemory) {
		ConsequenceAudioClipSetSample* cons = new (consMemory) ConsequenceAudioClipSetSample(*clip);
		addConsequence(cons);
	}
	else {
		actionLogger.note_record_failed();
	}
}
