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

#include "modulation/action/action_type.h"
#include "playback/recording_pass.h"

import std.compat;
import deluge.commands.history;

namespace deluge::model {

/// @return The app's undo history, over the action logger's steps (LoggerSteps). Interaction tier only.
[[nodiscard]] commands::History& history();

/// @brief The frontend's name for step @p step, given once it is committed: its kind, which commands does not hold.
void label_step(commands::StepId step, ActionType type) noexcept;

/// @brief [interaction] The records-behind run recording pass @p pass's writes commit into, made on its first use: they
///        go into the pass's step wherever newer steps have put it. It ends where the pass closes
///        (end_pass_runs_before()). Valid until the next call. Never on the render tier, which makes no run.
[[nodiscard]] commands::Run& pass_run(playback::RecordingPass pass);

/// @brief [interaction] Ends the runs of the passes before @p pass: their steps take nothing more.
void end_pass_runs_before(playback::RecordingPass pass);

/// @brief [interaction] Ends every pass's run: the history they record into is wiped (a load's, a song swap's), so no
///        run outlives the song it recorded for.
void end_pass_runs() noexcept;

/// @return How many passes' runs are open, for the specs.
[[nodiscard]] std::size_t pass_runs_open() noexcept;

} // namespace deluge::model
