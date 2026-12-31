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

#pragma once

#include "base/error.h"
#include "project/baselines.h"
#include "project/captured_versions.h"

import std.compat;
import deluge.commands.steps;

namespace deluge::model {

/// @brief The history's step store over the action logger (`actionLogger`): a commit is a step the logger opens or a
///        run's step it joins, undo and redo are the logger's, a visit is a VersionVisit. Interaction tier only.
///
/// - A run joins its step while that step is the logger's newest, takes more, and the UI's joinable veto
///   (`StepGates::joinable`) allows it; else its commit opens a step. A records-behind run is the recording pass
///   current when it began: its commits go into that pass's step (`ActionLogger::step_for`).
/// - A step opens with no type and no gate: the frontend asks its gate before the write and names the step after
///   (`label_step`).
/// - With no room for a step, NoStep says what happens: the newest step takes the pairs, the pairs are put back, or the
///   history breaks.
class LoggerSteps final : public commands::Steps {
public:
	[[nodiscard]] commands::RunState begin_run(bool records_behind) override;
	void end_run(commands::RunState& run) noexcept override;
	[[nodiscard]] std::optional<commands::StepId> run_step(const commands::RunState& run) const override;
	[[nodiscard]] std::expected<commands::StepId, Error> commit(project::Song& model, project::CapturedVersions pairs,
	                                                            commands::RunState* run,
	                                                            commands::NoStep no_step) override;
	[[nodiscard]] std::expected<commands::StepId, Error> undo() override;
	[[nodiscard]] std::expected<commands::StepId, Error> redo() override;
	[[nodiscard]] Error undo_refusal() const override;
	[[nodiscard]] std::optional<commands::StepId> next_undo() const override;
	[[nodiscard]] std::optional<commands::StepId> next_redo() const override;
	[[nodiscard]] commands::VisitSteps* open_visit() override;
	void free_visit(commands::VisitSteps* visit) noexcept override;
	void enforce_budget() override;
	void clear() override;
};

} // namespace deluge::model
