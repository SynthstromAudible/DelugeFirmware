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
#include "project/topology/ids.h"
#include <cstddef>
#include <cstdint>

class ParamCollection;
class Sound;
class ModelStack;

enum class ActionAddition {
	NOT_ALLOWED,
	ALLOWED,
	ALLOWED_ONLY_IF_NO_TIME_PASSED,
};

class ActionLogger {
public:
	ActionLogger();

	// warning - super not thread safe
	/// @param from_menu An Edit a menu makes: its step opens with the menu up, which a legacy menu edit's does not.
	Action* getNewAction(ActionType newActionType, ActionAddition addToExistingIfPossible = ActionAddition::NOT_ALLOWED,
	                     bool from_menu = false);
	void recordUnautomatedParamChange(ModelStackWithAutoParam const* modelStack,
	                                  ActionType actionType = ActionType::PARAM_UNAUTOMATED_VALUE_CHANGE);
	void recordTempoChange(uint64_t timePerBigBefore, uint64_t timePerBigAfter);
	void closeAction(ActionType actionType);
	void closeActionUnlessCreatedJustNow(ActionType actionType);
	void deleteAllLogs();
	/// @brief [interaction] Drops the newest undo step if it holds no record: one opened for an edit that failed.
	void drop_newest_step_if_empty();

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
	///        newest (it may be open); then, if they still do, the whole redo list. Called where a step closes: when
	///        getNewAction() opens the next one, and on closeAction(). It walks every record, so not per record.
	void enforce_budget();

#ifdef DELUGE_HOST
	/// @brief Host-only: sets the budget enforce_budget() keeps to.
	void set_budget_for_test(std::size_t bytes) noexcept { budget_bytes_ = bytes; }
	/// @brief Host-only: puts the budget back to kUndoBudgetBytes.
	void reset_budget_for_test() noexcept { budget_bytes_ = kUndoBudgetBytes; }
#endif
	void deleteLog(int32_t time);
	bool revert(TimeType time, bool updateVisually = true, bool doNavigation = true);
	void updateAction(Action* newAction);
	void undo();
	void redo();
	bool allowedToDoReversion();
	void notifyClipRecordingAborted(Clip* clip);
	/// @brief [interaction] Deletes the newest step when it is a RECORD step holding only @p clip's recording start:
	///        its take was aborted, so the step has nothing to undo.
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
	void deleteLastAction();

	std::size_t budget_bytes_{kUndoBudgetBytes}; ///< What enforce_budget() keeps to.
	bool history_broken_{false};                 ///< A failed record broke the history: settle() drops it.
};

extern ActionLogger actionLogger;
