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
#include "definitions.h"
#include "definitions_cxx.hpp"
#include "gui/ui/ui.h"
#include "gui/views/arranger_root.h"
#include "gui/views/audio_clip_root.h"
#include "gui/views/automation_root.h"
#include "gui/views/instrument_clip_root.h"
#include "gui/views/keyboard_root.h"
#include "gui/views/session_root.h"
#include "memory/general_memory_allocator.h"
#include "memory/heaps.h"
#include "model/action/action.h"
#include "model/action/clip_view_state.h"
#include "model/action/step_owner.h"
#include "model/channel/instance_copy.h"
#include "model/channel/recording_changes.h"
#include "model/clip/instrument_clip.h"
#include "model/clip/instrument_clip_minder.h"
#include "model/consequence/consequence_clip_begin_linear_record.h"
#include "model/consequence/consequence_param_change.h"
#include "model/consequence/consequence_tempo_change.h"
#include "model/edits/record_pairs.h"
#include "model/edits/reversible_edit.h"
#include "model/edits/version_visit.h"
#include "model/instrument/kit.h"
#include "model/model_log.h"
#include "model/model_stack.h"
#include "model/project_bridge/lane_target.h"
#include "model/song/clip_iterators.h"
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
#include "project/edit_keep_alive.h"
#include "project/topology/ids.h"
#include "util/exceptions.h"
#include "util/functions.h"
#include "util/note_editor_open.h"
#include "util/notify.h"
#include "util/pattern_load_open.h"
#include "util/scale_list_open.h"
import std.compat;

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
		if (firstAction[BEFORE]->type == ActionType::RECORD && !firstAction[BEFORE]->firstConsequence) {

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

	toDelete->prepareForDestruction(BEFORE, currentSong);
	toDelete->~Action();
	delugeDealloc(toDelete);
}

bool ActionLogger::may_open_step(ActionType type, bool from_menu) const {
	if (!currentSong) {
		return false;
	}
	// If not on a View, not allowed!
	// Exception for sound editor note editor UI which can edit notes on the grid
	// Exception for sound editor note row editor UI which can edit note rows on the grid
	// Exception for the pattern load browser, which pastes into the clip's note rows
	// Exception for the scale list, whose change of scale moves the clips' notes
	// Exception for a menu's Edit, made with the menu up: undoable as any Edit is
	// Exception for a recording's step: a take is not a menu's edit, and records whatever is on the screen
	// Exception for a browser's preview (a preset or definition browser over its view): what it lands is its step, and
	// only that kind of step opens under it
	const bool previews_step = preview_open() && type == preview_type();
	if ((getCurrentUI() != getRootUI()) && type != ActionType::RECORD && !from_menu
	    && (!(deluge::gui::ui::noteEditorOpen() || deluge::gui::ui::noteRowEditorOpen()))
	    && !deluge::gui::ui::patternLoadOpen() && !deluge::gui::ui::scaleListOpen() && !previews_step) {
		return false;
	}
	// Recording the arrangement records no undo
	return playbackHandler.recording != RecordingMode::ARRANGEMENT;
}

Action* ActionLogger::getNewAction(ActionType newActionType, ActionAddition addToExistingIfPossible, bool from_menu) {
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
	if (!may_open_step(newActionType, from_menu)) {
		return nullptr;
	}

	Action* newAction;

	// See if we can add to an existing action...
	if (addToExistingIfPossible != ActionAddition::NOT_ALLOWED && firstAction[BEFORE]
	    && firstAction[BEFORE]->openForAdditions && firstAction[BEFORE]->type == newActionType
	    && firstAction[BEFORE]->view == getRootUI()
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
	// it and get out (if we ran out of RAM while creating the ActionClipStates)
	newAction->nextAction = firstAction[BEFORE];
	firstAction[BEFORE] = newAction;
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
	newAction->serial = ++last_serial_;

	// Each instrument clip's view state, by id: no room for it, no step
	try {
		for (Clip* clip : AllClips::everywhere(currentSong)) {
			if (const std::optional<ClipViewState> state = ClipViewState::of(*clip)) {
				newAction->clip_states.emplace_back(deluge::project::ClipId{clip->id()}, *state);
			}
		}
	} catch (deluge::exception&) {
		newAction->~Action();
		delugeDealloc(actionMemory);
		return nullptr;
	}

	// And fill out all the snapshot stuff that the Action captures at a song-wide level
	newAction->yScrollSongView[BEFORE] = currentSong->getYScrollSongViewWithoutPendingOverdubs();
	newAction->xScrollClip[BEFORE] = currentSong->persistentView.xScroll[NAVIGATION_CLIP];
	newAction->xZoomClip[BEFORE] = currentSong->persistentView.xZoom[NAVIGATION_CLIP];

	newAction->yScrollArranger[BEFORE] = currentSong->persistentView.arrangementYScroll;
	newAction->xScrollArranger[BEFORE] = currentSong->persistentView.xScroll[NAVIGATION_ARRANGEMENT];
	newAction->xZoomArranger[BEFORE] = currentSong->persistentView.xZoom[NAVIGATION_ARRANGEMENT];

	newAction->modeNotes[BEFORE] = currentSong->project.scale.key.mode;

	newAction->tripletsOn = currentSong->persistentView.tripletsOn;
	newAction->tripletsLevel = currentSong->persistentView.tripletsLevel;
	newAction->affectEntireSongView = currentSong->persistentView.affectEntire;

	newAction->view = getRootUI();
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
	}
	return step;
}

void ActionLogger::free_held_step(Action* step) noexcept {
	step->prepareForDestruction(BEFORE, currentSong);
	step->~Action();
	delugeDealloc(step);
}

bool ActionLogger::put_back_held(Action& step) {
	if (step.firstConsequence == nullptr) {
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
	// Each kept clip's scroll after the step, by id. This runs at every recorded note: the states were taken in the
	// walk's order, so each clip is looked for where the last one was found first
	auto& states = newAction->clip_states;
	std::size_t expected = 0;
	for (Clip* clip : AllClips::everywhere(currentSong)) {
		if (clip->type != ClipType::INSTRUMENT || states.empty()) {
			continue;
		}
		const deluge::project::ClipId id{clip->id()};
		std::size_t at = expected < states.size() && states[expected].first == id ? expected : states.size();
		for (std::size_t i = 0; at == states.size() && i < states.size(); i++) {
			if (states[i].first == id) {
				at = i;
			}
		}
		if (at < states.size()) {
			states[at].second.y_scroll[AFTER] = static_cast<InstrumentClip*>(clip)->yScroll;
			expected = at + 1;
		}
	}

	newAction->yScrollSongView[AFTER] = currentSong->getYScrollSongViewWithoutPendingOverdubs();
	newAction->xScrollClip[AFTER] = currentSong->persistentView.xScroll[NAVIGATION_CLIP];
	newAction->xZoomClip[AFTER] = currentSong->persistentView.xZoom[NAVIGATION_CLIP];

	newAction->yScrollArranger[AFTER] = currentSong->persistentView.arrangementYScroll;
	newAction->xScrollArranger[AFTER] = currentSong->persistentView.xScroll[NAVIGATION_ARRANGEMENT];
	newAction->xZoomArranger[AFTER] = currentSong->persistentView.xZoom[NAVIGATION_ARRANGEMENT];

	newAction->modeNotes[AFTER] = currentSong->project.scale.key.mode;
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

void ActionLogger::recordUnautomatedParamChange(ModelStackWithAutoParam const* modelStack, ActionType actionType) {
	recordUnautomatedParamChange(deluge::bridge::target_of(*modelStack, std::nullopt), actionType);
}

void ActionLogger::recordUnautomatedParamChange(const deluge::bridge::LaneTarget& lane, ActionType actionType) {

	// If this is a param where you should not record automated param changes (e.g. tempo) then exit
	if (!deluge::modulation::params::records_unautomated_change(lane.kind, lane.param_id)) {
		return;
	}

	if (actionType == ActionType::PARAM_UNAUTOMATED_VALUE_CHANGE) {
		actionType = getParameterChangeActionType();
	}

	// While recording, the change goes in the pass's step
	Action* action = actionType == ActionType::RECORD ? step_for(actionType, deluge::playback::current_pass())
	                                                  : getNewAction(actionType, ActionAddition::ALLOWED);
	if (!action) {
		return;
	}

	action->recordParamChangeIfNotAlreadySnapshotted(lane, false);
}

void ActionLogger::recordTempoChange(uint64_t timePerBigBefore, uint64_t timePerBigAfter) {

	Action* action = getNewAction(ActionType::TEMPO_CHANGE, ActionAddition::ALLOWED);
	if (!action) {
		return;
	}

	// A step this joins keeps its oldest tempo: a legacy record's before-value is kept and its after-value updated,
	// and an edit's inverse already restores the tempo before it (its redo is the tempo undo replaces)
	if (action->firstConsequence != nullptr && action->firstConsequence->type == Consequence::TEMPO_CHANGE) {
		static_cast<ConsequenceTempoChange*>(action->firstConsequence)->timePerBig[AFTER] = timePerBigAfter;
	}
	else if (action->firstConsequence != nullptr && action->firstConsequence->type == Consequence::CONSEQUENCE_EDIT) {}
	else {

		void* consMemory = deluge::memory::alloc_sdram(sizeof(ConsequenceTempoChange));

		if (consMemory) {
			ConsequenceTempoChange* newConsequence =
			    new (consMemory) ConsequenceTempoChange(timePerBigBefore, timePerBigAfter);
			action->addConsequence(newConsequence);
		}
		else {
			note_record_failed();
		}
	}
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

		// If we're in a UI mode, and reverting this Action would mean changing UI, we have to disallow that.
		if (toRevert->view != getRootUI() && !isNoUIModeActive()) {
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
			deluge::edits::settle_kept_drums(*currentSong); // the step that went across holds its rows now
		}
		revertGeneration_++;

		toRevert->nextAction = firstAction[1 - time];
		firstAction[1 - time] = toRevert;
		return true;
	}

	return false;
}

enum class Animation {
	NONE,
	SCROLL,
	ZOOM,
	CLIP_MINDER_TO_SESSION,
	SESSION_TO_CLIP_MINDER,
	ENTER_KEYBOARD_VIEW,
	EXIT_KEYBOARD_VIEW,
	CHANGE_CLIP,
	CLIP_MINDER_TO_ARRANGEMENT,
	ARRANGEMENT_TO_CLIP_MINDER,
	SESSION_TO_ARRANGEMENT,
	ARRANGEMENT_TO_SESSION,
	ENTER_AUTOMATION_VIEW,
	EXIT_AUTOMATION_VIEW,
};

// doNavigation and updateVisually are only false when doing one of those undo-Clip-resize things as part of another
// Clip resize
void ActionLogger::revertAction(Action* action, bool updateVisually, bool doNavigation, TimeType time) {
	if (!putting_back_) {
		currentSong->deletePendingOverdubs(); // an undo's; a visit's put-back is no undo, and leaves them armed
	}

	// The step's clip and its clips' view states, by id: those the song holds now are brought back before the revert,
	// where undo's animations draw them; those the revert brings back, after it
	::Clip* step_clip =
	    action->current_clip ? currentSong->clipForId(std::to_underlying(*action->current_clip)) : nullptr;
	std::vector<std::size_t> states_after_revert;
	try {
		states_after_revert.reserve(action->clip_states.size());
	} catch (deluge::exception&) {
		// No room: clips the revert brings back keep the view state they had
	}

	Animation whichAnimation = Animation::NONE;
	uint32_t songZoomBeforeTransition = currentSong->persistentView.xZoom[NAVIGATION_CLIP];
	uint32_t arrangerZoomBeforeTransition = currentSong->persistentView.xZoom[NAVIGATION_ARRANGEMENT];

	if (doNavigation) {

		// If it's an arrangement record action...
		if (action->type == ActionType::ARRANGEMENT_RECORD) {

			// If user is in song view or arranger view, just stay in that UI.
			if (arrangerIs(getCurrentUI()) || getCurrentUI() == &sessionView) {
				action->view = getRootUI();

				// If in arranger view, don't go scrolling anywhere - that'd just visually confuse things
				if (arrangerIs(getCurrentUI())) {
					action->xScrollArranger[time] = currentSong->persistentView.xScroll[NAVIGATION_ARRANGEMENT];
				}
			}
		}

		// We only want to display one animation

		// A browser can undo its preview while still open. Restore the data underneath it without navigating
		// away or treating the overlay as a timeline screen for scroll/zoom animations. A step whose clip the song does
		// not hold now (the revert may bring it back) takes no animation: they enter or change to that clip
		const bool step_clip_held = !action->current_clip || step_clip != nullptr;
		if (updateVisually && getCurrentUI() == getRootUI() && step_clip_held) {

			// Switching between session / arranger
			if (action->view == &sessionView && arrangerIs(getCurrentUI())) {
				whichAnimation = Animation::ARRANGEMENT_TO_SESSION;
			}
			else if (arrangerIs(action->view) && getCurrentUI() == &sessionView) {
				whichAnimation = Animation::SESSION_TO_ARRANGEMENT;
			}

			// Switching between session and clip view
			else if (action->view == &sessionView && getCurrentUI()->toClipMinder()) {
				whichAnimation = Animation::CLIP_MINDER_TO_SESSION;
			}
			else if (action->view->toClipMinder() && getCurrentUI() == &sessionView) {
				whichAnimation = Animation::SESSION_TO_CLIP_MINDER;
			}

			// Entering / exiting arranger
			else if (arrangerIs(action->view) && getCurrentUI()->toClipMinder()) {
				whichAnimation = Animation::CLIP_MINDER_TO_ARRANGEMENT;
			}
			else if (action->view->toClipMinder() && arrangerIs(getCurrentUI())) {
				whichAnimation = Animation::ARRANGEMENT_TO_CLIP_MINDER;
			}

			// Then entering or exiting keyboard view
			else if (action->view == &keyboardScreen && getCurrentUI() != &keyboardScreen) {
				whichAnimation = Animation::ENTER_KEYBOARD_VIEW;
			}
			else if (action->view != &keyboardScreen && getCurrentUI() == &keyboardScreen) {
				whichAnimation = Animation::EXIT_KEYBOARD_VIEW;
			}

			// Then entering or exiting automation view
			else if (automation_is(action->view) && !automation_is(getCurrentUI())) {
				whichAnimation = Animation::ENTER_AUTOMATION_VIEW;
			}
			else if (!automation_is(action->view) && automation_is(getCurrentUI())) {
				whichAnimation = Animation::EXIT_AUTOMATION_VIEW;
			}

			// Or if we've changed Clip but ended up back in the same view...
			else if (getCurrentUI()->toClipMinder() && getCurrentClip() != step_clip) {
				whichAnimation = Animation::CHANGE_CLIP;
			}

			// Or if none of those is happening, we might like to do a horizontal zoom or scroll - only if [vertical
			// scroll isn't changed], and we're not on keyboard view
			else {
				if (getCurrentUI() != &keyboardScreen) {

					if (arrangerIs(getCurrentUI())) {
						if (currentSong->persistentView.xZoom[NAVIGATION_ARRANGEMENT] != action->xZoomArranger[time]) {
							whichAnimation = Animation::ZOOM;
						}

						else if (currentSong->persistentView.xScroll[NAVIGATION_ARRANGEMENT]
						         != action->xScrollArranger[time]) {
							whichAnimation = Animation::SCROLL;
						}
					}

					else {
						if (currentSong->persistentView.xZoom[NAVIGATION_CLIP] != action->xZoomClip[time]) {
							whichAnimation = Animation::ZOOM;
						}

						else if (currentSong->persistentView.xScroll[NAVIGATION_CLIP] != action->xScrollClip[time]) {
							whichAnimation = Animation::SCROLL;
						}
					}
				}
			}
		}

		// Change some stuff that'll need to get changed in any case
		currentSong->persistentView.xZoom[NAVIGATION_CLIP] = action->xZoomClip[time];
		currentSong->persistentView.xZoom[NAVIGATION_ARRANGEMENT] = action->xZoomArranger[time];

		// Restore states of each Clip
		for (std::size_t i = 0; i < action->clip_states.size(); i++) {
			const auto& [id, state] = action->clip_states[i];
			::Clip* clip = currentSong->clipForId(std::to_underlying(id));
			if (clip == nullptr) {
				if (states_after_revert.size() < states_after_revert.capacity()) {
					states_after_revert.push_back(i);
				}
			}
			else if (clip->type == ClipType::INSTRUMENT) {
				// The gold knobs edit the selected row's params unless they act on the whole clip
				if (state.restore(*static_cast<InstrumentClip*>(clip), time)) {
					deluge::project::edit_keep_alive().request_focus(clip->id());
					deluge::base::notify::raise(deluge::base::notify::Dirty::ModTarget);
				}
			}
		}

		// Vertical scroll
		currentSong->persistentView.songViewYScroll = action->yScrollSongView[time];
		currentSong->persistentView.arrangementYScroll = action->yScrollArranger[time];

		// Musical Scale
		currentSong->project.scale.key.mode = action->modeNotes[time];

		// Other stuff
		// currentSong->modKnobMode = action->modKnobModeSongView;
		currentSong->persistentView.affectEntire = action->affectEntireSongView;
		currentSong->persistentView.tripletsOn = action->tripletsOn;
		currentSong->persistentView.tripletsLevel = action->tripletsLevel;

		// Now do the animation we decided on - for animations which we prefer to set up before reverting the actual
		// action
		if (whichAnimation == Animation::SCROLL && arrangerIs(getCurrentUI())) {
			bool worthDoingAnimation = arrangerInitiateXScroll(action->xScrollArranger[time]);
			if (!worthDoingAnimation) {
				whichAnimation = Animation::NONE;
				goto otherOption;
			}
		}
		else {
otherOption:
			if (!arrangerIs(getCurrentUI()) || whichAnimation != Animation::ZOOM) {
				currentSong->persistentView.xScroll[NAVIGATION_ARRANGEMENT] =
				    action->xScrollArranger[time]; // Have to do this if we didn't do the actual scroll animation yet
					                               // some scrolling happened
			}
		}

		if (whichAnimation == Animation::SCROLL && !arrangerIs(getCurrentUI())) {
			undoClipScroll(action->xScrollClip[time]);
		}
		else if (arrangerIs(getCurrentUI()) || whichAnimation != Animation::ZOOM) {
			currentSong->persistentView.xScroll[NAVIGATION_CLIP] =
			    action->xScrollClip[time]; // Have to do this if we didn't do the actual scroll animation yet some
				                           // scrolling happened
		}

		if (whichAnimation == Animation::ZOOM) {
			if (arrangerIs(getCurrentUI())) {
				arrangerInitiateXZoom(howMuchMoreMagnitude(action->xZoomArranger[time], arrangerZoomBeforeTransition),
				                      action->xScrollArranger[time], arrangerZoomBeforeTransition);
			}
			else {
				undoClipZoom(howMuchMoreMagnitude(action->xZoomClip[time], songZoomBeforeTransition),
				             action->xScrollClip[time], songZoomBeforeTransition);
			}
		}

		else if (whichAnimation == Animation::CLIP_MINDER_TO_SESSION) {
			sessionTransitionToSessionView();
		}

		else if (whichAnimation == Animation::SESSION_TO_CLIP_MINDER && step_clip != nullptr) {
			sessionTransitionToViewForClip(step_clip);
			goto currentClipSwitchedOver; // Skip the below - our call to transitionToViewForClip will switch it over
			                              // for us
		}

		// Swap currentClip over. Can only do this after calling transitionToSessionView(). Previously, we did this much
		// earlier, causing a crash. Hopefully moving it later here is ok...
		if (step_clip != nullptr) { // none for a song not yet in a clip view, or a clip the revert brings back
			currentSong->setCurrentClip(step_clip);
		}
	}

currentClipSwitchedOver:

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

	// The clips the revert brought back: their view states, and the step's clip if it was one of them
	if (doNavigation) {
		for (const std::size_t i : states_after_revert) {
			const auto& [id, state] = action->clip_states[i];
			::Clip* clip = currentSong->clipForId(std::to_underlying(id));
			if (clip != nullptr && clip->type == ClipType::INSTRUMENT) {
				// The gold knobs edit the selected row's params unless they act on the whole clip
				if (state.restore(*static_cast<InstrumentClip*>(clip), time)) {
					deluge::project::edit_keep_alive().request_focus(clip->id());
					deluge::base::notify::raise(deluge::base::notify::Dirty::ModTarget);
				}
			}
		}
		if (step_clip == nullptr && action->current_clip) {
			if (::Clip* clip = currentSong->clipForId(std::to_underlying(*action->current_clip))) {
				currentSong->setCurrentClip(clip);
			}
		}
	}

	// Some "animations", we prefer to do after we've reverted the action
	if (whichAnimation == Animation::ENTER_KEYBOARD_VIEW) {
		changeRootUI(&keyboardScreen);
	}

	else if (whichAnimation == Animation::EXIT_KEYBOARD_VIEW) {

		if (getCurrentClip()->onAutomationClipView) {
			changeRootUI(&automation_root_view());
		}
		else {
			changeRootUI(&instrumentClipRootView());
		}
	}

	else if (whichAnimation == Animation::ENTER_AUTOMATION_VIEW) {
		changeRootUI(&automation_root_view());
	}

	else if (whichAnimation == Animation::EXIT_AUTOMATION_VIEW) {
		automation_reset_shortcut_blinking();
		if (getCurrentClip()->type == ClipType::INSTRUMENT) {
			changeRootUI(&instrumentClipRootView());
		}
		else {
			changeRootUI(&audioClipView);
		}
	}

	else if (whichAnimation == Animation::CHANGE_CLIP) {
		if (action->view != getCurrentUI()) {
			changeRootUI(action->view);
		}
		else {
			getCurrentUI()->focusRegained();
			// if changing clips, the section / clip name may need to be refreshed on the display
			renderUIsForOled();
			renderingNeededRegardlessOfUI(); // Didn't have this til March 2020, and stuff didn't update. Guess this is
			                                 // just needed? Can't remember specifics just now
		}
	}

	else if (whichAnimation == Animation::CLIP_MINDER_TO_ARRANGEMENT) {
		arrangerOpenAsRoot();
	}

	else if (whichAnimation == Animation::ARRANGEMENT_TO_CLIP_MINDER) {
		if (getCurrentClip()->type == ClipType::AUDIO) {
			changeRootUI(&audioClipView);
		}
		else if (getCurrentInstrumentClip()->onKeyboardScreen) {
			changeRootUI(&keyboardScreen);
		}
		else if (getCurrentClip()->onAutomationClipView) {
			changeRootUI(&automation_root_view());
		}
		else {
			changeRootUI(&instrumentClipRootView());
		}
	}

	else if (whichAnimation == Animation::SESSION_TO_ARRANGEMENT) {
		arrangerOpenAsRoot();
	}

	else if (whichAnimation == Animation::ARRANGEMENT_TO_SESSION) {
		changeRootUI(&sessionView);
	}

	if (updateVisually) {
		UI* currentUI = getCurrentUI();

		if (instrumentClipIs(currentUI)) {
			// If we're not animating away from this view (but something like scrolling sideways would be allowed)
			if (whichAnimation != Animation::CLIP_MINDER_TO_SESSION
			    && whichAnimation != Animation::CLIP_MINDER_TO_ARRANGEMENT) {
				deluge::base::notify::raise(deluge::base::notify::Dirty::RowColours);
				if (whichAnimation == Animation::NONE) {
					deluge::base::notify::raise(deluge::base::notify::Dirty::GridMain);
					deluge::base::notify::raise(deluge::base::notify::Dirty::GridSidebar);
				}
			}
		}
		else if (automation_is(currentUI)) {
			// If we're not animating away from this view (but something like scrolling sideways would be allowed)
			if (whichAnimation != Animation::CLIP_MINDER_TO_SESSION
			    && whichAnimation != Animation::CLIP_MINDER_TO_ARRANGEMENT) {
				if (getCurrentClip()->type == ClipType::INSTRUMENT) {
					deluge::base::notify::raise(deluge::base::notify::Dirty::RowColours);
				}
				if (whichAnimation == Animation::NONE) {
					deluge::base::notify::raise(deluge::base::notify::Dirty::GridMain);
					deluge::base::notify::raise(deluge::base::notify::Dirty::GridSidebar);
				}
			}
		}
		else if (currentUI == &audioClipView) {
			if (whichAnimation == Animation::NONE) {
				deluge::base::notify::raise(deluge::base::notify::Dirty::GridMain);
				deluge::base::notify::raise(deluge::base::notify::Dirty::GridSidebar);
			}
		}
		else if (currentUI == &keyboardScreen) {
			if (whichAnimation != Animation::ENTER_KEYBOARD_VIEW) {
				deluge::base::notify::raise(deluge::base::notify::Dirty::GridMain);
			}
		}
		// Got to try this even if we're supposedly doing a horizontal scroll animation or something cos that may have
		// failed if the Clip wasn't long enough before we did the action->revert() ...
		else if (currentUI == &sessionView) {
			deluge::base::notify::raise(deluge::base::notify::Dirty::GridMain);
			deluge::base::notify::raise(deluge::base::notify::Dirty::GridSidebar);
		}
		else if (arrangerIs(currentUI)) {
			arrangerRefreshRows(whichAnimation == Animation::NONE);
		}

		// Usually need to re-display the mod LEDs etc, but not if either of these animations is happening, which means
		// that it'll happen anyway when the animation finishes - and also, if we just deleted the Clip which was the
		// activeModControllableClip, well that'll temporarily be pointing to invalid stuff. Check the actual UI mode
		// rather than the whichAnimation variable we've been using in this function, because under some circumstances
		// that'll bypass the actual animation / UI-mode. We would also put the "explode" animation for transitioning
		// *to* arranger here, but it just doesn't get used during reversion.
		if (!isUIModeActive(UI_MODE_AUDIO_CLIP_COLLAPSING) && !isUIModeActive(UI_MODE_INSTRUMENT_CLIP_COLLAPSING)
		    && !isUIModeActive(UI_MODE_IMPLODE_ANIMATION)) {
			deluge::base::notify::raise(deluge::base::notify::Dirty::ViewLeds);
		}

		// So long as we're not gonna animate to different UI...
		switch (whichAnimation) {
		case Animation::CLIP_MINDER_TO_SESSION:
		case Animation::SESSION_TO_CLIP_MINDER:
		case Animation::CLIP_MINDER_TO_ARRANGEMENT:
		case Animation::ARRANGEMENT_TO_CLIP_MINDER:
			break;

		default:
			ClipMinder* clipMinder = getCurrentUI()->toClipMinder();
			if (clipMinder) {
				if (getCurrentClip()->type == ClipType::INSTRUMENT) {
					instrumentClipMinderSetLedStates(*clipMinder);
				}
			}
			else if (getCurrentUI() == &sessionView) {
				sessionSetLedStates();
			}
			refreshTripletsLed(*getCurrentUI());
		}
	}

#ifdef DELUGE_HOST
	deluge::model::revert_probe::note_reversion_done(deluge::model::published_topology() != nullptr
	                                                 && deluge::model::published_generation()
	                                                        == deluge::model::topology_generation());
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
}

void ActionLogger::drop_newest_step_if_empty() {
	if (firstAction[BEFORE] != nullptr && firstAction[BEFORE]->firstConsequence == nullptr) {
		deleteLastAction();
	}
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
			bytes += step->memory_bytes();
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
		total -= (*droppable)->memory_bytes();
		delete_step(droppable);
	}
	if (total > budget_bytes_) {
		deleteLog(AFTER);
	}
}

void ActionLogger::deleteLog(int32_t time) {
	while (firstAction[time]) {
		Action* toDelete = firstAction[time];

		firstAction[time] = firstAction[time]->nextAction;

		toDelete->prepareForDestruction(time, currentSong);
		toDelete->~Action();
		delugeDealloc(toDelete);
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
#ifdef undoLedX
		indicator_leds::indicateAlertOnLed(undoLedX, undoLedY);
#else
		deluge::base::notify::notice("Undo", deluge::base::notify::Notice::Kind::Console);
#endif
	}
}

void ActionLogger::redo() {
	if (revert(AFTER)) {
#ifdef redoLedX
		indicator_leds::indicateAlertOnLed(redoLedX, redoLedY);
#else
		deluge::base::notify::notice("Redo", deluge::base::notify::Notice::Kind::Console);
#endif
	}
}

const uint32_t reversionUIModes[] = {
    UI_MODE_AUDITIONING,
    UI_MODE_HOLDING_ARRANGEMENT_ROW_AUDITION,
    UI_MODE_CLIP_PRESSED_IN_SONG_VIEW,
    UI_MODE_HOLDING_HORIZONTAL_ENCODER_BUTTON,
    0,
};

bool ActionLogger::allowedToDoReversion() {
	if (preview_open()) {
		return false; // a browser's preview is open: its cancel is its undo
	}
	for (const deluge::edits::VersionVisit* visit = open_visits_; visit != nullptr; visit = visit->next_open_) {
		if (visit->refuses_reversion()) {
			return false; // a running take's: its sound, source and range stay as it began on them
		}
	}
	if (const UI* ui = getCurrentUI(); ui != getRootUI() || (ui != nullptr && ui->refuses_reversion())) {
		return false;
	}
	return currentSong && isUIModeWithinRange(reversionUIModes);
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
			const Consequence* const first = step->firstConsequence;
			// A RECORD Action can have no Consequences (e.g. one just made for an unfinished auto-overdub)
			if (first != nullptr && first->next == nullptr && first->type == Consequence::CLIP_BEGIN_LINEAR_RECORD
			    && static_cast<const ConsequenceClipBeginLinearRecord*>(first)->clip() == clip) {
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
	step->prepareForDestruction(BEFORE, currentSong);
	step->~Action();
	delugeDealloc(step);
}

void ActionLogger::free_redo_steps(Action* list) noexcept {
	while (list != nullptr) {
		Action* const next = list->nextAction;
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
}

void ActionLogger::close_preview() noexcept {
	if (!preview_open()) {
		return;
	}
	preview_serial_ = 0;
	Action* const aside = std::exchange(redo_aside_, nullptr);
	if (newest_serial() <= preview_anchor_ && firstAction[AFTER] == nullptr) {
		firstAction[AFTER] = aside; // the history is as the preview found it
		return;
	}
	free_redo_steps(aside);
}
