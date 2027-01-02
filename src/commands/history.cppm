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

/// @file
/// @brief The undo history: writes' transactions become steps, which undo and redo restore.
export module deluge.commands.history;

import std;
import deluge.project.transaction;
export import deluge.commands.steps;
export import deluge.commands.run;

export namespace deluge::commands {

/// @brief A preview or a browse: writes held in a step of their own off the history, committed as the newest step or
///        put back. Move-only; an open visit is cancelled when dropped.
class Visit {
public:
	/// @brief The visit @p visit of @p steps, or none open (null: no room for it).
	Visit(Steps& steps, VisitSteps* visit) noexcept : steps_{&steps}, visit_{visit} {}
	Visit(Visit&& other) noexcept;
	Visit& operator=(Visit&& other) noexcept;
	Visit(const Visit&) = delete;
	Visit& operator=(const Visit&) = delete;
	~Visit();

	/// @return Whether it is open: neither committed nor cancelled, and no history wipe since.
	[[nodiscard]] bool is_open() const noexcept;
	/// @brief Adds @p transaction's pairs to the visit's step; nothing when it is not open.
	void record(project::Transaction&& transaction);
	/// @brief The visit's step becomes the history's newest. Closes the visit.
	/// @return Its id; kNoStep when it held nothing or was not open.
	[[nodiscard]] std::expected<StepId, Error> commit();
	/// @brief Puts back what the visit wrote, part by part: a part a step changed since stands. Closes the visit.
	VisitEnd cancel();

private:
	/// @brief Gives the visit's step back to its store.
	void release() noexcept;

	Steps* steps_;
	VisitSteps* visit_; ///< null once closed, or with none opened
};

/// @brief The undo history. A write's transaction becomes a step by commit(); undo and redo restore a step's pairs.
///        It holds no step kind and no gate: the frontend names steps by their ids and asks its own gates.
class History {
public:
	/// @brief A history over @p steps, which outlives it.
	constexpr explicit History(Steps& steps) noexcept : steps_{steps} {}
	History(const History&) = delete;
	History& operator=(const History&) = delete;
	History(History&&) = delete;
	History& operator=(History&&) = delete;
	~History() = default;

	/// @return A run whose commits are one step while that step is the newest; @p records_behind for a recording pass,
	///         which may record into its step behind newer ones.
	[[nodiscard]] Run begin_run(bool records_behind = false);
	/// @return A recording pass's run for @p owner, the step store's name for the pass: begin_run(true) names the pass
	///         recording now, and a pass's writes committed after a later pass began name their own.
	[[nodiscard]] Run begin_run_behind(std::uint32_t owner);
	/// @return The step @p run's next commit joins: its step while it is the newest and takes more; none otherwise.
	[[nodiscard]] std::optional<StepId> run_step(const Run& run) const;
	/// @brief Makes @p transaction's pairs a step, or adds them to @p run's step (keeping each record's first
	///        "before"). An empty transaction changes nothing, the redo list included. A run that ended commits as
	///        none.
	/// @return The step that holds the pairs; kNoStep where none does (empty, or a broken history).
	[[nodiscard]] std::expected<StepId, Error> commit(project::Transaction&& transaction, Run* run = nullptr,
	                                                  NoStep no_step = NoStep::FoldIntoNewest);
	/// @brief Restores the newest step's pairs (redo: the oldest undone).
	/// @return The step; Error::NO_ERROR_BUT_GET_OUT where nothing was reverted.
	[[nodiscard]] std::expected<StepId, Error> undo();
	[[nodiscard]] std::expected<StepId, Error> redo();
	/// @return What undo() would refuse with now; Error::NONE where it would run.
	[[nodiscard]] Error undo_refusal() const;
	/// @return The step undo (redo) would revert; none with none.
	[[nodiscard]] std::optional<StepId> next_undo() const;
	[[nodiscard]] std::optional<StepId> next_redo() const;
	/// @return A visit: writes held in a step of their own until committed or put back. Not open with no room.
	[[nodiscard]] Visit open_visit();
	/// @brief Drops the oldest steps while the history holds more than its budget.
	void enforce_budget();
	/// @brief Drops every step: a song load, the only wipe.
	void clear();

private:
	Steps& steps_;
};

} // namespace deluge::commands
