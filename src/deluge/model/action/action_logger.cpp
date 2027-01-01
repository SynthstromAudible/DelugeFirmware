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
#include "model/action/action_logger.h"
#include "base/notify/dirty_set.h"
#include "base/notify/notice_queue.h"
#include "board_config.h" // PLACE_SDRAM_TEXT: the history's commits, interaction tier only
#include "definitions.h"
#include "definitions_cxx.hpp"
#include "memory/general_memory_allocator.h"
#include "memory/heaps.h"
#include "model/action/action.h"
#include "model/action/history.h"
#include "model/action/step_owner.h"
#include "model/action/step_views.h"
#include "model/channel/instance_copy.h"
#include "model/channel/recording_changes.h"
#include "model/clip/clip_reconciler.h"
#include "model/clip/instrument_clip.h"
#include "model/consequence/consequence.h"
#include "model/edits/record_pairs.h"
#include "model/edits/reversible_edit.h"
#include "model/edits/version_visit.h"
#include "model/instrument/kit.h"
#include "model/model_log.h"
#include "model/model_stack.h"
#include "model/project_bridge/lane_target.h"
#include "model/song/song.h"
#include "model/topology/revert_probe.h"
#include "model/topology/topology_generation.h"
#include "model/topology/topology_publication.h"
#include "modulation/action/action_type.h"
#include "modulation/automation/record_events.h"
#include "modulation/automation/working_copies.h"
#include "modulation/params/lane_publication.h"
#include "modulation/params/param_behaviour.h"
#include "playback/mode/arrangement.h"
#include "playback/mode/playback_mode.h"
#include "playback/mode/session.h"
#include "playback/playback_handler.h"
#include "playback/playhead_checks.h"
#include "playback/recording_pass.h"
#include "processing/engines/audio_engine.h"
#include "project/lane_write_scope.h"
#include "project/shared.h"
#include "project/topology/ids.h"
#include "util/notify.h"
import std.compat;
import deluge.project.takes;

using namespace deluge::log::literals;
using deluge::model::model_log;

ActionLogger actionLogger{};

ActionLogger::ActionLogger() {
	firstAction[BEFORE] = nullptr;
	firstAction[AFTER] = nullptr;
}

void ActionLogger::deleteLastActionIfEmpty() {
	if (firstAction[BEFORE]) {

		// There are probably more cases where we might want to do this, but I've only done it for recording so far
		// Paul: reinstating the original for now because it seems there are broken pointers in this list which lead to
		// crashes, we need to fix after release while (!firstAction[BEFORE]->firstConsequence) {
		if (firstAction[BEFORE]->type == ActionType::RECORD && firstAction[BEFORE]->empty()) {

			deleteLastAction();
		}
	}
}

void ActionLogger::deleteLastAction() {
#if ALPHA_OR_BETA_VERSION
	if (deluge::memory::onRenderTier()) {
		++deluge::modulation::renderUndoCloses;
	}
#endif
	Action* toDelete = firstAction[BEFORE];

	firstAction[BEFORE] = firstAction[BEFORE]->nextAction;

	forget_step(*toDelete);
	toDelete->prepareForDestruction(BEFORE, currentSong);
	toDelete->~Action();
	delugeDealloc(toDelete);
	heads_moved();
}

void ActionLogger::heads_moved() {
	if (views_ != nullptr) {
		views_->heads_changed();
	}
}

void ActionLogger::forget_step(const Action& step) {
	if (views_ != nullptr) {
		views_->dropped(step.id);
	}
}

std::size_t ActionLogger::step_bytes(const Action& step) const noexcept {
	return step.memory_bytes() + (views_ != nullptr ? views_->memory_bytes(step.id) : 0);
}

void ActionLogger::note_clip_scroll_home(const Action& step) {
	if (views_ != nullptr) {
		views_->clip_scroll_home(step.id);
	}
}

void ActionLogger::note_clip_y_scroll_before(const Action& step, deluge::project::ClipId clip, int32_t y_scroll) {
	if (views_ != nullptr) {
		views_->clip_y_scroll_before(step.id, clip, y_scroll);
	}
}

bool ActionLogger::may_open_step(ActionType type) const {
	if (!currentSong || song_loading_) {
		return false; // no song, or one being released or loaded: no step until the loaded song's UI is up
	}
	// While a browser's preview is open (a preset or definition browser over its view), what it lands is its step:
	// only that kind of step opens under it, and a recording's, which records whatever is on the screen. Any other
	// write folds into the preview's step
	if (preview_open() && type != preview_type() && type != ActionType::RECORD) {
		return false;
	}
	// Recording the arrangement records no undo
	return playbackHandler.recording != RecordingMode::ARRANGEMENT;
}

Action* ActionLogger::getNewAction(ActionType newActionType, ActionAddition addToExistingIfPossible) {
#if ALPHA_OR_BETA_VERSION
	if (deluge::memory::onRenderTier()) {
		++deluge::modulation::renderUndoCalls;
	}
#endif
	deluge::playback::noteActionBegun();

	if (!currentSong) {
		return nullptr;
	}
	deleteLog(AFTER);
	if (!may_open_step(newActionType)) {
		return nullptr;
	}

	Action* newAction;

	// See if we can add to an existing action...
	if (addToExistingIfPossible != ActionAddition::NOT_ALLOWED && firstAction[BEFORE]
	    && firstAction[BEFORE]->openForAdditions && firstAction[BEFORE]->type == newActionType
	    && (!gates_ || gates_->joinable == firstAction[BEFORE]->id)
	    && (addToExistingIfPossible == ActionAddition::ALLOWED
	        || firstAction[BEFORE]->creationTime == AudioEngine::audioSampleTimer)) {
		newAction = firstAction[BEFORE];
	}

	// If we can't do that...
	else {
		newAction = open_step(newActionType, /*keep_newest_open=*/false);
		if (newAction == nullptr) {
			return nullptr;
		}
	}

	updateAction(newAction);

	return newAction;
}

Action* ActionLogger::open_step(ActionType type, bool keep_newest_open) {
	deleteLastActionIfEmpty();

	// Make sure we close off any existing action, unless it may still record behind the new one
	if (firstAction[BEFORE] && !keep_newest_open) {
		firstAction[BEFORE]->openForAdditions = false;
	}

	Action* const newAction = make_step(type);
	if (newAction == nullptr) {
		return nullptr;
	}
	// Only now put the new action into the list of undo actions - because in making it, we may have decided to delete
	// it and get out (if we ran out of RAM while the UI kept its view)
	newAction->nextAction = firstAction[BEFORE];
	firstAction[BEFORE] = newAction;
	heads_moved();
	enforce_budget(); // the previous step is closed, or records behind this one only while its pass's notes drain
	return newAction;
}

Action* ActionLogger::make_step(ActionType type) {
	void* actionMemory = deluge::memory::alloc_sdram(sizeof(Action));

	if (!actionMemory) {
		model_log::debug("no ram to create new Action"_f);
		return nullptr;
	}

	Action* newAction = new (actionMemory) Action(type);
	newAction->id = next_step_id_++;
	newAction->serial = ++last_serial_;

	// The UI keeps where the step was made: no room for it, no step
	if (views_ != nullptr && !views_->opened(newAction->id)) {
		newAction->~Action();
		delugeDealloc(actionMemory);
		return nullptr;
	}

	if (Clip* current = getCurrentClip(); current != nullptr) {
		newAction->current_clip = deluge::project::ClipId{current->id()};
	}
	return newAction;
}

Action* ActionLogger::make_held_step(ActionType type) {
	return make_step(type);
}

void ActionLogger::link_step(Action* step) {
	deleteLastActionIfEmpty();
	if (firstAction[BEFORE] != nullptr) {
		firstAction[BEFORE]->openForAdditions = false;
	}
	step->serial = ++last_serial_; // the newest: the steps made while it was held came before it
	step->nextAction = firstAction[BEFORE];
	firstAction[BEFORE] = step;
	heads_moved();
	updateAction(step);
	step->openForAdditions = false;
	deleteLog(AFTER);
	enforce_budget();
}

Action* ActionLogger::detach_newest_step() {
	Action* const step = firstAction[BEFORE];
	if (step != nullptr) {
		firstAction[BEFORE] = step->nextAction;
		step->nextAction = nullptr;
		heads_moved();
	}
	return step;
}

void ActionLogger::free_held_step(Action* step) noexcept {
	forget_step(*step);
	step->prepareForDestruction(BEFORE, currentSong);
	step->~Action();
	delugeDealloc(step);
}

bool ActionLogger::put_back_held(Action& step) {
	if (step.empty()) {
		return false; // it holds nothing: nothing to put back
	}
	const bool was_reverting = std::exchange(reverting_, true);
	const bool was_putting_back = std::exchange(putting_back_, true);
	bool kept = false;
	{
		const deluge::edits::LenientPutBack lenient;
		revertAction(&step, false, false, BEFORE); // no view moves: the visit's screen stays as it is
		kept = lenient.kept();
	}
	putting_back_ = was_putting_back;
	reverting_ = was_reverting;
	return kept;
}

void ActionLogger::note_visit(deluge::edits::VersionVisit& visit) noexcept {
	forget_visit(visit);
	visit.next_open_ = open_visits_;
	open_visits_ = &visit;
}

void ActionLogger::forget_visit(deluge::edits::VersionVisit& visit) noexcept {
	for (deluge::edits::VersionVisit** link = &open_visits_; *link != nullptr; link = &(*link)->next_open_) {
		if (*link == &visit) {
			*link = visit.next_open_;
			visit.next_open_ = nullptr;
			return;
		}
	}
}

namespace {

/// @return The pass @p owner names, or none for an owner that is not a pass.
std::optional<deluge::playback::RecordingPass> pass_of(const StepOwner& owner) {
	if (const auto* pass = std::get_if<deluge::playback::RecordingPass>(&owner)) {
		return *pass;
	}
	return std::nullopt;
}

/// @return Whether @p newer may stand in front of the step of @p owner while that step still records: a RECORD step of
///         a later pass. Plan B's delta inverses relax this to "always".
bool may_record_behind(const Action& newer, const StepOwner& owner) {
	if (newer.type != ActionType::RECORD || !newer.owner) {
		return false;
	}
	const std::optional<deluge::playback::RecordingPass> newer_pass = pass_of(*newer.owner);
	const std::optional<deluge::playback::RecordingPass> pass = pass_of(owner);
	return newer_pass && pass && std::to_underlying(*newer_pass) > std::to_underlying(*pass);
}

} // namespace

Action* ActionLogger::open_step_of(const StepOwner& owner) const {
	for (Action* step = firstAction[BEFORE]; step != nullptr; step = step->nextAction) {
		if (step->owner == owner && step->openForAdditions) {
			return step;
		}
		if (!may_record_behind(*step, owner)) {
			break;
		}
	}
	return nullptr;
}

Action* ActionLogger::step_for(ActionType type, const StepOwner& owner) {
#if ALPHA_OR_BETA_VERSION
	if (deluge::memory::onRenderTier()) {
		++deluge::modulation::renderUndoCalls;
	}
#endif
	deluge::playback::noteActionBegun();
	if (!currentSong || playbackHandler.recording == RecordingMode::ARRANGEMENT) {
		return nullptr;
	}
	for (Action* step = firstAction[BEFORE]; step != nullptr; step = step->nextAction) {
		if (step->owner == owner && step->openForAdditions) {
			deleteLog(AFTER); // a change recorded ends what there was to redo
			if (step == firstAction[BEFORE]) {
				updateAction(step); // a step behind a newer one keeps the view as its pass left it
			}
			return step;
		}
		if (!may_record_behind(*step, owner)) {
			break;
		}
	}
	deleteLog(AFTER);
	Action* const opened = open_step(type, /*keep_newest_open=*/true);
	if (opened == nullptr) {
		return nullptr;
	}
	opened->owner = owner;
	// The step it went in front of stays open only when its owner may still record behind it: an earlier pass's
	if (Action* const older = opened->nextAction;
	    older != nullptr && !(older->owner && may_record_behind(*opened, *older->owner))) {
		older->openForAdditions = false;
	}
	updateAction(opened);
	return opened;
}

void ActionLogger::close_passes_before(deluge::playback::RecordingPass pass) {
	for (Action* step = firstAction[BEFORE]; step != nullptr; step = step->nextAction) {
		if (!step->owner) {
			continue;
		}
		if (const std::optional<deluge::playback::RecordingPass> step_pass = pass_of(*step->owner);
		    step_pass && std::to_underlying(*step_pass) < std::to_underlying(pass)) {
			step->openForAdditions = false;
		}
	}
}

void ActionLogger::updateAction(Action* newAction) {
	// The view now is the step's view after it: the UI's to keep
	if (views_ != nullptr) {
		views_->updated(newAction->id);
	}
}

ActionType ActionLogger::getParameterChangeActionType() const {
	// Live parameter edits belong to the recording transaction, even when the
	// parameter itself has no automation. Otherwise these edits (e.g. MIDI
	// expression) split RECORD actions, repeatedly snapshotting the same note
	// and automation data until undo history consumes all available memory.
	if (playbackHandler.recording == RecordingMode::NORMAL && playbackHandler.isEitherClockActive()) {
		return ActionType::RECORD;
	}
	return ActionType::PARAM_UNAUTOMATED_VALUE_CHANGE;
}

Action* ActionLogger::recordUnautomatedParamChange(const deluge::bridge::LaneTarget& lane, ActionType actionType) {

	// If this is a param where you should not record automated param changes (e.g. tempo) then exit
	if (!deluge::modulation::params::records_unautomated_change(lane.kind, lane.param_id)) {
		return nullptr;
	}

	if (actionType == ActionType::PARAM_UNAUTOMATED_VALUE_CHANGE) {
		actionType = getParameterChangeActionType();
	}

	// While recording, the change goes in the pass's step
	return actionType == ActionType::RECORD ? step_for(actionType, deluge::playback::current_pass())
	                                        : getNewAction(actionType, ActionAddition::ALLOWED);
}

// Returns whether anything was reverted.
// doNavigation and updateVisually are only false when doing one of those undo-Clip-resize things as part of another
// Clip resize.
bool ActionLogger::revert(TimeType time, bool updateVisually, bool doNavigation) {
	model_log::debug("ActionLogger::revert"_f);
	deluge::modulation::LaneOperation operation; // its lanes published for the render once it is whole
	if (currentSong != nullptr) {
		deluge::channel::remove_dropped_clips(*currentSong); // no gesture holds a clip or a place here
		// What is undone includes every value recorded, every change the render made to a take and every recording
		// begun: like any new step, a change recorded here ends what there was to redo
		deluge::modulation::commit_take(*currentSong);
		// Undo and redo rewrite lanes a take's working copies would overwrite at the next commit: the take ends here
		deluge::modulation::releaseWorkingCopies();
	}

	settle(); // a history a failed record broke has nothing to undo
	deleteLastActionIfEmpty();

	if (firstAction[time]) {
		Action* toRevert = firstAction[time];

		// If we're in a UI mode, and reverting this Action would mean changing UI, we have to disallow that: the
		// UI's decision
		if (gates_ && gates_->revertible[time] != toRevert->id) {
			return false;
		}
		// A step one of whose records cannot go back as things stand (a route with no slot) stays where it is. What
		// ran above stands: the take is committed and ended, and a failed record's history settled, as at any undo
		// pressed
		if (currentSong != nullptr) {
			if (const Error refused = toRevert->revert_refusal(*currentSong); refused != Error::NONE) {
				deluge::base::notify::notice(refused);
				return false;
			}
		}

		firstAction[time] = firstAction[time]->nextAction;

		{
			const bool outer = std::exchange(reverting_, true);
			revertAction(toRevert, updateVisually, doNavigation, time);
			reverting_ = outer;
		}
		if (currentSong != nullptr) {
			deluge::edits::settle_kept_drums(*currentSong);    // the step that went across holds its rows now
			deluge::model::settle_waiting_clips(*currentSong); // a clip its pairs listed is back, or left unmade
		}
		revertGeneration_++;

		toRevert->nextAction = firstAction[1 - time];
		firstAction[1 - time] = toRevert;
		heads_moved();
		return true;
	}

	return false;
}

// doNavigation and updateVisually are only false when doing one of those undo-Clip-resize things as part of another
// Clip resize
void ActionLogger::revertAction(Action* action, bool updateVisually, bool doNavigation, TimeType time) {
	if (!putting_back_) {
		currentSong->deletePendingOverdubs(); // an undo's; a visit's put-back is no undo, and leaves them armed
	}

	// The step's view comes back around its records, by the UI: before them, the view and the step's current clip;
	// after them, the clips they brought back and the screen they change to. With no UI the current clip, the song's
	// own, still comes back
	const deluge::model::RevertNote note{.step = action->id,
	                                     .time = time,
	                                     .type = action->type,
	                                     .current_clip = action->current_clip,
	                                     .navigate = doNavigation,
	                                     .update_visually = updateVisually};
	::Clip* step_clip = nullptr;
	if (doNavigation && time == BEFORE) {
		// The scale mode the step opened in, which the views lay a clip's rows out by as they navigate
		action->revert_early(*currentSong);
	}
	if (views_ != nullptr) {
		views_->reverting(note);
	}
	else if (doNavigation && action->current_clip) {
		step_clip = currentSong->clipForId(std::to_underlying(*action->current_clip));
		if (step_clip != nullptr) {
			currentSong->setCurrentClip(step_clip);
		}
	}

	alignas(ModelStackWithAutoParam) char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStack* modelStack = setupModelStackWithSong(modelStackMemory, currentSong);

	Error error = Error::NONE;
	{
#ifdef DELUGE_HOST
		deluge::model::revert_probe::Walk walk;
#endif
		error = action->revert(time, modelStack);
	}
	// The walk is whole: its lanes and topology go to the render once, now, before the playback mode re-reads them
	deluge::modulation::publishOperationNow();

	if (views_ != nullptr) {
		views_->reverted(note);
	}
	else if (doNavigation && step_clip == nullptr && action->current_clip) {
		// The step's clip, which the revert brought back
		if (::Clip* clip = currentSong->clipForId(std::to_underlying(*action->current_clip))) {
			currentSong->setCurrentClip(clip);
		}
	}

	if (updateVisually) {
		// Each scene draws the revert's changes to what it shows (the clip views and the arranger take their rows and
		// colours again) and ignores the facts for what it does not.
		deluge::base::notify::raise(deluge::base::notify::Dirty::RowColours);
		deluge::base::notify::raise(deluge::base::notify::Dirty::GridMain);
		deluge::base::notify::raise(deluge::base::notify::Dirty::GridSidebar);
		// The view LEDs are set again, their blink starting over.
		deluge::base::notify::raise(deluge::base::notify::Dirty::ViewLeds);
	}

#ifdef DELUGE_HOST
	// The playback mode re-reads the song on the interaction tier: from the newest snapshot, which the render takes
	// with the pass's batch
	deluge::model::revert_probe::note_reversion_done(
	    currentSong != nullptr && deluge::model::newest_topology(*currentSong) != nullptr
	    && deluge::model::newest_generation(*currentSong) == deluge::model::topology_generation());
#endif
	if (playbackHandler.isEitherClockActive()) {
		currentPlaybackMode->reversionDone(); // Re-gets automation and stuff
	}

	// If there was an actual error in the reversion itself...
	if (error != Error::NONE) {
		deluge::base::notify::notice(error);

		deleteAllLogs();
	}
}

void ActionLogger::closeAction(ActionType actionType) {
	if (firstAction[BEFORE] && firstAction[BEFORE]->type == actionType) {
		firstAction[BEFORE]->openForAdditions = false;
	}
	enforce_budget();
}

void ActionLogger::closeActionUnlessCreatedJustNow(ActionType actionType) {
	if (firstAction[BEFORE] && firstAction[BEFORE]->type == actionType
	    && firstAction[BEFORE]->creationTime != AudioEngine::audioSampleTimer) {
		firstAction[BEFORE]->openForAdditions = false;
	}
}

void ActionLogger::deleteAllLogs() {
	// Open visits are let go of with the history: their held steps hold what the wipe frees
	while (open_visits_ != nullptr) {
		deluge::edits::VersionVisit* const visit = open_visits_;
		open_visits_ = visit->next_open_;
		visit->next_open_ = nullptr;
		visit->drop();
	}
	deleteLog(BEFORE);
	deleteLog(AFTER);
	free_redo_steps(std::exchange(redo_aside_, nullptr));
	free_redo_steps(std::exchange(fold_redo_aside_, nullptr));
	preview_serial_ = 0;
	history_broken_ = false; // nothing is left that a failed record broke
	if (currentSong != nullptr) {
		currentSong->live.takes.forget(); // no redo is left to turn an undone overdub on again
	}
	deluge::model::end_pass_runs();
}

void ActionLogger::drop_newest_step_if_empty() {
	if (firstAction[BEFORE] != nullptr && firstAction[BEFORE]->empty()) {
		deleteLastAction();
	}
}

PLACE_SDRAM_TEXT Action* ActionLogger::open_step_for_commit() {
#if ALPHA_OR_BETA_VERSION
	if (deluge::memory::onRenderTier()) {
		++deluge::modulation::renderUndoCalls;
	}
#endif
	deluge::playback::noteActionBegun();
	deleteLog(AFTER);
	Action* const step = open_step(ActionType::MISC, /*keep_newest_open=*/false);
	if (step != nullptr) {
		updateAction(step);
	}
	return step;
}

PLACE_SDRAM_TEXT Action* ActionLogger::step_of(uint32_t id) const noexcept {
	for (Action* list : firstAction) {
		for (Action* step = list; step != nullptr; step = step->nextAction) {
			if (step->id == id) {
				return step;
			}
		}
	}
	return nullptr;
}

PLACE_SDRAM_TEXT void ActionLogger::label_step(uint32_t id, ActionType type) noexcept {
	if (Action* const step = step_of(id); step != nullptr) {
		step->type = type;
	}
}

PLACE_SDRAM_TEXT void ActionLogger::close_step(uint32_t id) {
	if (firstAction[BEFORE] != nullptr && firstAction[BEFORE]->id == id) {
		firstAction[BEFORE]->openForAdditions = false;
	}
	enforce_budget();
}

PLACE_SDRAM_TEXT void ActionLogger::close_pass(deluge::playback::RecordingPass pass) {
	for (Action* step = firstAction[BEFORE]; step != nullptr; step = step->nextAction) {
		if (step->owner == StepOwner{pass}) {
			step->openForAdditions = false;
		}
	}
	enforce_budget(); // a closed pass step is the budget's to drop
}

PLACE_SDRAM_TEXT bool ActionLogger::visit_refuses_reversion() const noexcept {
	for (const deluge::edits::VersionVisit* visit = open_visits_; visit != nullptr; visit = visit->next_open_) {
		if (visit->refuses_reversion()) {
			return true;
		}
	}
	return false;
}

uint32_t ActionLogger::newest_serial() const noexcept {
	return firstAction[BEFORE] != nullptr ? firstAction[BEFORE]->serial : 0;
}

void ActionLogger::open_fold() noexcept {
	if (folding_) {
		return;
	}
	folding_ = true;
	fold_anchor_ = newest_serial();
	fold_redo_aside_ = std::exchange(firstAction[AFTER], nullptr);
	heads_moved();
}

void ActionLogger::close_fold() {
	if (!std::exchange(folding_, false)) {
		return;
	}
	Action* const aside = std::exchange(fold_redo_aside_, nullptr);
	bool held = false; // a step older than the writes is there to take them
	for (const Action* step = firstAction[BEFORE]; step != nullptr && !held; step = step->nextAction) {
		held = step->serial <= fold_anchor_;
	}
	while (firstAction[BEFORE] != nullptr && firstAction[BEFORE]->serial > fold_anchor_) {
		Action* const newest = firstAction[BEFORE];
		Action* const into = newest->nextAction;
		if (held && newest->firstConsequence != nullptr) {
			Consequence* last = newest->firstConsequence;
			while (last->next != nullptr) {
				last = last->next;
			}
			last->next = into->firstConsequence;
			into->firstConsequence = std::exchange(newest->firstConsequence, nullptr);
		}
		deleteLastAction();
	}
	if (held && firstAction[AFTER] == nullptr) {
		firstAction[AFTER] = aside; // every write is in a step the redo history came after
		heads_moved();
		return;
	}
	free_redo_steps(aside);
}

void ActionLogger::settle() {
	if (history_broken_) {
		deleteAllLogs();
	}
}

std::size_t ActionLogger::undo_memory_bytes() const noexcept {
	std::size_t bytes = 0;
	for (const Action* list : firstAction) {
		for (const Action* step = list; step != nullptr; step = step->nextAction) {
			bytes += step_bytes(*step);
		}
	}
	return bytes;
}

void ActionLogger::enforce_budget() {
#if ALPHA_OR_BETA_VERSION
	if (deluge::memory::onRenderTier()) {
		++deluge::modulation::renderUndoCloses;
	}
#endif
	// An open owner step is spared wherever it is: its pass may still record into it (the current pass, or an earlier
	// one whose noted changes the drain has not taken yet)
	std::size_t total = undo_memory_bytes();
	while (total > budget_bytes_ && firstAction[BEFORE] != nullptr) {
		// The oldest step that may go: never the newest (it may be open)
		Action** droppable = nullptr;
		for (Action** link = &firstAction[BEFORE]->nextAction; *link != nullptr; link = &(*link)->nextAction) {
			if (!(*link)->owner || !(*link)->openForAdditions) {
				droppable = link;
			}
		}
		if (droppable == nullptr) {
			break;
		}
		total -= step_bytes(**droppable);
		delete_step(droppable);
	}
	if (total > budget_bytes_) {
		deleteLog(AFTER);
	}
}

void ActionLogger::deleteLog(int32_t time) {
	const bool any = firstAction[time] != nullptr;
	while (firstAction[time]) {
		Action* toDelete = firstAction[time];

		firstAction[time] = firstAction[time]->nextAction;

		forget_step(*toDelete);
		toDelete->prepareForDestruction(time, currentSong);
		toDelete->~Action();
		delugeDealloc(toDelete);
	}
	if (any && views_ != nullptr) {
		views_->heads_changed();
	}
}

void ActionLogger::undo() {

	// Before we go and revert the most recent Action, there are a few recording-related states we first want to have a
	// go at cancelling out of. These are treated as special cases here rather than being Consequences because they're
	// never redoable: their "undoing" is a special case of cancellation.

	// But, this is to be done very sparingly! I used to have more of these which did things like deleting Clips for
	// which linear recording was ongoing. But then what if other Consequences, e.g. param automation, had been recorded
	// for those? Reverting those would call functions on invalid pointers. So instead, do just use regular Actions and
	// Consequences for everything possible. And definitely don't delete any Clips here.

	// If currently recording an arrangement from session, we have to stop doing so first
	if (playbackHandler.recording == RecordingMode::ARRANGEMENT) {
		playbackHandler.recording = RecordingMode::OFF;
		currentSong->resumeClipsClonedForArrangementRecording();
		// The take's instances into the store and its undo into its step, so the revert below undoes the whole take
		deluge::channel::finish_take(*currentSong);

		deluge::base::notify::raise(deluge::base::notify::Dirty::ViewLeds); // the song LED back
		playbackHandler.setLedStates();
	}

	// Or if recording tempoless, gotta stop that
	else if (playbackHandler.playbackState && !playbackHandler.isEitherClockActive()) {
		playbackHandler.endPlayback();
		goto displayUndoMessage;
	}

	// Or if recording linearly to arrangement, gotta exit that mode
	else if (playbackHandler.playbackState && playbackHandler.recording != RecordingMode::OFF
	         && currentPlaybackMode == &arrangement) {
		arrangement.endAnyLinearRecording();
		// The take's end into the store and its RECORD step, so the revert below undoes the take as it ended
		deluge::channel::commit_instance_copies(*currentSong);
	}

	// Ok, do the actual undo.
	if (revert(BEFORE)) {
displayUndoMessage:
		deluge::base::notify::notice("Undo", deluge::base::notify::Notice::Kind::Console);
	}
}

void ActionLogger::redo() {
	if (revert(AFTER)) {
		deluge::base::notify::notice("Redo", deluge::base::notify::Notice::Kind::Console);
	}
}

bool ActionLogger::allowedToDoReversion() {
	if (preview_open()) {
		return false; // a browser's preview is open: its cancel is its undo
	}
	if (visit_refuses_reversion()) {
		return false; // a running take's: its sound, source and range stay as it began on them
	}
	if (reversion_gate_ != nullptr && !reversion_gate_()) {
		return false;
	}
	return currentSong != nullptr;
}

void ActionLogger::notifyClipRecordingAborted(Clip* clip) {
	deluge::channel::forget_recording_start(*clip); // its start, not yet recorded, has nothing to undo
	deluge::channel::forget_recording_changes(deluge::project::ClipId{clip->id()}); // nor what it changed since
	if (deluge::memory::onRenderTier()) {
		// The render deletes no step: the commit drops the one its start was recorded in
		deluge::channel::note_recording_change({.kind = deluge::channel::RecordingChange::Kind::TAKE_ABORTED,
		                                        .clip = deluge::project::ClipId{clip->id()}});
		return;
	}
	drop_step_of_start_only(deluge::project::ClipId{clip->id()});
}

void ActionLogger::drop_step_of_start_only(deluge::project::ClipId clip) {
	// The take's step is its pass's, wherever later passes' steps have put it; a step opened by type alone is looked
	// at only when newest
	for (Action** link = &firstAction[BEFORE]; *link != nullptr; link = &(*link)->nextAction) {
		Action* const step = *link;
		if (step->type == ActionType::RECORD) {
			if (const auto* const take = step->sole_take_of(clip); take != nullptr) {
				// Where the store still holds the mark the step wrote, what it replaced goes back unfollowed (the take
				// is aborted already), so an older step's pair of the clip still finds the version it left. A newer
				// step's mark of the key stands: its own pair puts back the version it found
				if (currentSong != nullptr && currentSong->project.takes.version(take->key) == take->after) {
					const deluge::project::LaneWriteScope scope{deluge::project::LaneWrite::Undo};
					currentSong->project.takes.restore(take->key, take->before, {});
				}
				delete_step(link);
				return;
			}
		}
		if (!step->owner) {
			return;
		}
	}
}

void ActionLogger::delete_step(Action** link) {
#if ALPHA_OR_BETA_VERSION
	if (deluge::memory::onRenderTier()) {
		++deluge::modulation::renderUndoCloses;
	}
#endif
	Action* const step = *link;
	*link = step->nextAction;
	forget_step(*step);
	step->prepareForDestruction(BEFORE, currentSong);
	step->~Action();
	delugeDealloc(step);
	heads_moved();
}

void ActionLogger::free_redo_steps(Action* list) noexcept {
	while (list != nullptr) {
		Action* const next = list->nextAction;
		forget_step(*list);
		list->prepareForDestruction(AFTER, currentSong);
		list->~Action();
		delugeDealloc(list);
		list = next;
	}
}

void ActionLogger::open_preview(uint32_t serial, ActionType type) noexcept {
	if (preview_open()) {
		close_preview();
	}
	preview_serial_ = serial;
	preview_type_ = type;
	preview_anchor_ = newest_serial();
	redo_aside_ = std::exchange(firstAction[AFTER], nullptr);
	heads_moved();
}

void ActionLogger::close_preview() noexcept {
	if (!preview_open()) {
		return;
	}
	preview_serial_ = 0;
	Action* const aside = std::exchange(redo_aside_, nullptr);
	if (newest_serial() <= preview_anchor_ && firstAction[AFTER] == nullptr) {
		firstAction[AFTER] = aside; // the history is as the preview found it
		heads_moved();
		return;
	}
	free_redo_steps(aside);
}
