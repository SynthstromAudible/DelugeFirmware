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

#pragma once

#include "definitions_cxx.hpp"
#include "model/action/action.h"
#include "model/action/step_owner.h"
#include "modulation/action/action_type.h"
#include "playback/recording_pass.h"
#include "project/topology/ids.h"
import std.compat;

class ParamCollection;
class Sound;
class ModelStack;
namespace deluge::edits {
class VersionVisit;
}
namespace deluge::bridge {
struct LaneTarget;
}

enum class ActionAddition {
	NOT_ALLOWED,
	ALLOWED,
	ALLOWED_ONLY_IF_NO_TIME_PASSED,
};

class ActionLogger {
public:
	ActionLogger();

	/// @brief Whether getNewAction() can open a step of @p type now: a song, a view on screen (or one of the screens
	///        whose edits are undoable), and the arrangement not recording. getNewAction() drops the redo history
	///        first, as an edit made without a step goes ahead; an edit refused without one asks this first and keeps
	///        it.
	[[nodiscard]] bool may_open_step(ActionType type, bool from_menu) const;
	// warning - super not thread safe
	/// @param from_menu An Edit a menu makes: its step opens with the menu up, which a legacy menu edit's does not.
	Action* getNewAction(ActionType newActionType, ActionAddition addToExistingIfPossible = ActionAddition::NOT_ALLOWED,
	                     bool from_menu = false);
	/// @brief [interaction] The step @p owner records into: its own, when every newer step is one may_record_behind()
	///        allows past (a later pass's RECORD step); else a new step of @p type for it at the front. The step found
	///        ends the redo history as any change does, and takes the view now as its after-state only when newest.
	///        No screen gate and no view join apply.
	/// @return The step, or null as getNewAction() gives it (no song, the arrangement records, no room).
	Action* step_for(ActionType type, const StepOwner& owner);
	/// @brief [interaction] Closes every step of a pass before @p pass: nothing noted in those passes is left to drain,
	///        so none records into them again. Called by the drain with the pass current when it took the channel.
	void close_passes_before(deluge::playback::RecordingPass pass);
	void recordUnautomatedParamChange(ModelStackWithAutoParam const* modelStack,
	                                  ActionType actionType = ActionType::PARAM_UNAUTOMATED_VALUE_CHANGE);
	/// @brief Record @p lane's value change with no automation, unless its param records none (the tempo).
	void recordUnautomatedParamChange(const deluge::bridge::LaneTarget& lane,
	                                  ActionType actionType = ActionType::PARAM_UNAUTOMATED_VALUE_CHANGE);
	void recordTempoChange(uint64_t timePerBigBefore, uint64_t timePerBigAfter);
	void closeAction(ActionType actionType);
	void closeActionUnlessCreatedJustNow(ActionType actionType);
	/// @brief Drops both lists, and lets go of an open preview with the redo history it set aside.
	void deleteAllLogs();
	/// @return A step made as open_step() makes one, linked into no history: a visit's held step (VersionVisit).
	[[nodiscard]] Action* make_held_step(ActionType type);
	/// @brief Links @p step, a held step, as the history's newest, closed: the redo history ends.
	void link_step(Action* step);
	/// @brief Unlinks the history's newest step, for a visit to hold; null with none.
	[[nodiscard]] Action* detach_newest_step();
	/// @brief Frees @p step, a step no history holds.
	void free_held_step(Action* step) noexcept;
	/// @brief Puts back what @p step, a held step, holds, as an undo does, but part by part: a part changed since
	///        stands, and nothing is refused.
	/// @return Whether a part changed since stood.
	bool put_back_held(Action& step);
	/// @brief [interaction] @p visit is open: a history wipe lets go of it.
	void note_visit(deluge::edits::VersionVisit& visit) noexcept;
	/// @brief [interaction] @p visit is closed; nothing when it is not noted.
	void forget_visit(deluge::edits::VersionVisit& visit) noexcept;

	/// @return The newest undo step's serial (Action::serial), or 0 with none: steps with a larger one opened after.
	[[nodiscard]] uint32_t newest_serial() const noexcept;

	/// @brief [interaction] A preview (edits::PreviewScope) numbered @p serial opens: the redo history is set aside
	///        until it closes, and undo and redo are refused meanwhile. One already open is closed first, as committed.
	///        Its steps are of @p type.
	void open_preview(uint32_t serial, ActionType type) noexcept;
	/// @brief [interaction] The open preview closes. The set-aside redo history comes back when the undo history
	///        holds no step opened since the preview did (a cancel took its own back, a failed load dropped its own);
	///        else it goes, as after any new step.
	void close_preview() noexcept;
	/// @return The open preview's serial, or 0 with none open.
	[[nodiscard]] uint32_t preview_serial() const noexcept { return preview_serial_; }
	/// @return Whether a preview is open.
	[[nodiscard]] bool preview_open() const noexcept { return preview_serial_ != 0; }
	/// @return The type of the open preview's steps.
	[[nodiscard]] ActionType preview_type() const noexcept { return preview_type_; }
	/// @return The newest step's serial when the open preview opened: its own steps have larger ones.
	[[nodiscard]] uint32_t preview_anchor() const noexcept { return preview_anchor_; }
	/// @brief [interaction] Drops the newest undo step if it holds no record: one opened for an edit that failed.
	void drop_newest_step_if_empty();
	/// @brief [interaction] Writes no gesture made begin: the redo history is set aside until close_fold().
	void open_fold() noexcept;
	/// @brief [interaction] The writes since open_fold() end. The steps they opened fold into the newest step older
	///        than them, their records, newest first, ahead of its own, so its undo takes them back with it, and the
	///        redo history comes back. With no older step they go, nothing holding what they replaced, and the redo
	///        history goes with them.
	void close_fold();

	/// @return Whether an undo or redo is running: what a view does inside one (its focus coming back) is part of it,
	///         not a gesture.
	[[nodiscard]] bool reverting() const noexcept { return reverting_; }

	/// @brief [interaction] A record the open step needed could not be made. A step missing a record would undo into
	///        a state that never existed, so the history is dropped at the next safe point (settle()). Not at once: the
	///        gesture recording may still hold its step.
	void note_record_failed() noexcept { history_broken_ = true; }

	/// @return Whether a failed record broke the history, which settle() then drops.
	[[nodiscard]] bool history_broken() const noexcept { return history_broken_; }

	/// @brief [interaction] Drops the history if a failed record broke it. Where no gesture holds a step: the end of a
	///        job, and the start of an undo or redo.
	void settle();

	/// The bytes undo and redo may hold together before the oldest steps are dropped: at least 4 MiB, and eight times
	/// the largest history the undo gates build, so ordinary editing never meets it. It counts what each record holds
	/// for itself, not a detached clip or output a deletion's record keeps alive (that is the song's memory, held a
	/// while longer), nor the allocator's per-block overhead.
	static constexpr std::size_t kUndoBudgetBytes = std::size_t{4} * 1024 * 1024;

	/// @return The bytes both lists hold, every step's records included.
	[[nodiscard]] std::size_t undo_memory_bytes() const noexcept;

	/// @brief [interaction] While both lists together hold more than the budget, drops the oldest undo step, never the
	///        newest (it may be open) nor an open owner step (its pass may still record into it); then, if
	///        they still do, the whole redo list. Called where a step closes: when getNewAction() opens the next one,
	///        and on closeAction(). It walks every record, so not per record.
	void enforce_budget();

#ifdef DELUGE_HOST
	/// @brief Host-only: sets the budget enforce_budget() keeps to.
	void set_budget_for_test(std::size_t bytes) noexcept { budget_bytes_ = bytes; }
	/// @brief Host-only: puts the budget back to kUndoBudgetBytes.
	void reset_budget_for_test() noexcept { budget_bytes_ = kUndoBudgetBytes; }
	/// @brief Host-only: as though an undo or redo were running, for what a view does inside one.
	void set_reverting_for_test(bool on) noexcept { reverting_ = on; }
#endif
	void deleteLog(int32_t time);
	bool revert(TimeType time, bool updateVisually = true, bool doNavigation = true);
	void updateAction(Action* newAction);
	void undo();
	void redo();
	bool allowedToDoReversion();
	void notifyClipRecordingAborted(Clip* clip);
	/// @brief [interaction] Deletes the RECORD step holding only @p clip's recording start, its take aborted, so the
	///        step has nothing to undo: the newest, or one behind it among steps opened for an owner.
	void drop_step_of_start_only(deluge::project::ClipId clip);

	Action* firstAction[2]{};
	/// @brief How many undos and redos have been applied: what a view that keeps its own state beside the song's (the
	///        performance view's presses) compares to tell an undo from any other write.
	[[nodiscard]] uint32_t revertGeneration() const { return revertGeneration_; }

	/// @brief The Action type a parameter change records into: the recording's while one runs, so live edits join it.
	ActionType getParameterChangeActionType() const;

private:
	uint32_t revertGeneration_ = 0;
	void revertAction(Action* action, bool updateVisually, bool doNavigation, TimeType time);
	void deleteLastActionIfEmpty();
	/// @brief Opens a step of @p type at the front of the undo list, with the song's view state before it.
	/// @param keep_newest_open Leave the step it goes in front of open (the caller closes it or not); else close it.
	/// @return The step, or null when there is no room for it.
	Action* open_step(ActionType type, bool keep_newest_open);
	/// @brief A new step, its view as the song stands now, in no list: null with no room.
	Action* make_step(ActionType type);
	/// @brief Unlinks and frees the undo step @p link points at.
	void delete_step(Action** link);
	void deleteLastAction();

	/// @brief Frees the redo-side steps of the list starting at @p list.
	static void free_redo_steps(Action* list) noexcept;

	std::size_t budget_bytes_{kUndoBudgetBytes};        ///< What enforce_budget() keeps to.
	uint32_t last_serial_{0};                           ///< The serial open_step() gave its latest step.
	deluge::edits::VersionVisit* open_visits_{nullptr}; ///< The open visits, newest first.
	uint32_t preview_serial_{0};                        ///< The open preview's serial, or 0.
	uint32_t preview_anchor_{0};                        ///< newest_serial() when the open preview opened.
	ActionType preview_type_{};                         ///< The open preview's steps' type.
	Action* redo_aside_{nullptr};                       ///< The redo history the open preview set aside.
	bool folding_{false};                               ///< Writes no gesture made are running (open_fold()).
	uint32_t fold_anchor_{0};                           ///< newest_serial() when they began.
	Action* fold_redo_aside_{nullptr};                  ///< The redo history set aside while they run.
	bool history_broken_{false};                        ///< A failed record broke the history: settle() drops it.
	bool reverting_{false};                             ///< An undo or redo is running.
	bool putting_back_{false};                          ///< A visit's held step is being put back.
};

extern ActionLogger actionLogger;
