/*
 * Copyright © 2026 Synthstrom Audible Limited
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

module;

#include "base/error.h"
#include "project/capture_stores.h"
#include "project/captured_versions.h"

/// @file
/// @brief What the history's steps are named by, and the step store the history runs over until it holds its own steps.
export module deluge.commands.steps;

import std;

export namespace deluge::commands {

/// A step's name: unique while the history lives, never reused. The frontend keys a step's views, its label and its
/// gates by it.
using StepId = std::uint32_t;

/// No step: what a commit that made none returns.
inline constexpr StepId kNoStep = 0;

/// @brief When a write cannot become a step (no room for one): it folds into the newest step, is refused with nothing
/// changed, or breaks the history.
enum class NoStep : std::uint8_t {
	FoldIntoNewest, ///< the newest step takes the write's pairs; with none, nothing holds them
	Refuse,         ///< what the write changed is put back, and the commit fails
	BreakHistory,   ///< the write stands and the history is dropped: older steps would undo onto it
};

/// What a visit's cancel left.
enum class VisitEnd : std::uint8_t {
	PutBack, ///< everything the visit wrote is as it found it
	Partly,  ///< a part a step changed since stands; the rest is put back
	Dropped, ///< a history wipe let go of the visit: nothing was put back
};

/// @brief A run's state, which the step store reads and writes: the step its commits join, and whether it records
///        behind newer steps.
struct RunState {
	StepId step = kNoStep;       ///< the step its last commit went into; none before its first
	bool records_behind = false; ///< a recording pass's: it may record into its step behind newer ones
	std::uint32_t owner = 0;     ///< the step store's own name for what the run records for
};

/// @brief A visit's own step, held off the history while the visit is open: the step store's.
class VisitSteps {
public:
	VisitSteps() = default;
	VisitSteps(const VisitSteps&) = delete;
	VisitSteps& operator=(const VisitSteps&) = delete;
	VisitSteps(VisitSteps&&) = delete;
	VisitSteps& operator=(VisitSteps&&) = delete;
	virtual ~VisitSteps() = default;
	/// @return Whether the visit is open: neither committed nor cancelled, and no history wipe since.
	[[nodiscard]] virtual bool is_open() const noexcept = 0;
	/// @brief Adds @p pairs, of @p model's records, to the visit's step.
	virtual void record(project::Song& model, project::CapturedVersions pairs) = 0;
	/// @brief The visit's step becomes the history's newest, after the steps made while it was open.
	/// @return Its id; kNoStep when it held nothing.
	[[nodiscard]] virtual std::expected<StepId, Error> commit() = 0;
	/// @brief Puts back what the visit's step holds, part by part.
	virtual VisitEnd cancel() = 0;
};

/// @brief The steps the history holds, and the rules of their lists. The history runs over one until it holds its own
///        steps; the app gives it one.
class Steps {
public:
	Steps() = default;
	Steps(const Steps&) = delete;
	Steps& operator=(const Steps&) = delete;
	Steps(Steps&&) = delete;
	Steps& operator=(Steps&&) = delete;
	virtual ~Steps() = default;

	/// @return A new run's state: it holds no step yet.
	[[nodiscard]] virtual RunState begin_run(bool records_behind) = 0;
	/// @brief @p run ends: its step takes nothing more.
	virtual void end_run(RunState& run) noexcept = 0;
	/// @return The step @p run's next commit joins; none where it opens one.
	[[nodiscard]] virtual std::optional<StepId> run_step(const RunState& run) const = 0;
	/// @brief Makes @p pairs, of @p model's records, a step, or adds them to @p run's; @p no_step says what happens
	/// with
	///        no room for a step. @p pairs is never empty.
	/// @return The step that holds them; kNoStep where none does.
	[[nodiscard]] virtual std::expected<StepId, Error> commit(project::Song& model, project::CapturedVersions pairs,
	                                                          RunState* run, NoStep no_step) = 0;
	/// @return The step undone (redone).
	[[nodiscard]] virtual std::expected<StepId, Error> undo() = 0;
	[[nodiscard]] virtual std::expected<StepId, Error> redo() = 0;
	/// @return What undo() would refuse with now; Error::NONE where it would run.
	[[nodiscard]] virtual Error undo_refusal() const = 0;
	/// @return The step undo (redo) would revert; none with none.
	[[nodiscard]] virtual std::optional<StepId> next_undo() const = 0;
	[[nodiscard]] virtual std::optional<StepId> next_redo() const = 0;
	/// @return A visit's own step, open; null with no room for it.
	[[nodiscard]] virtual VisitSteps* open_visit() = 0;
	/// @brief Frees @p visit, which open_visit() gave.
	virtual void free_visit(VisitSteps* visit) noexcept = 0;
	/// @brief Drops the oldest steps while the history holds more than its budget.
	virtual void enforce_budget() = 0;
	/// @brief Drops every step, and lets go of every open visit.
	virtual void clear() = 0;
};

} // namespace deluge::commands
