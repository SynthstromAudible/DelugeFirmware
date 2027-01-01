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

#include "model/action/history.h"

#include "model/action/action_logger.h"
#include "model/action/logger_steps.h"
#include "modulation/action/action_type.h"
#include "playback/recording_pass.h"

import std.compat;
import deluge.commands.history;

namespace deluge::model {

commands::History& history() {
	// Constant-initialised: no guard on each call, and alive past every static a dynamic initialiser made (a held
	// track's moves end their run on it at exit)
	static constinit LoggerSteps steps;
	static constinit commands::History held{steps};
	return held;
}

void label_step(commands::StepId step, ActionType type) noexcept {
	actionLogger.label_step(step, type);
}

namespace {

/// @brief A pass's open run.
struct PassRun {
	playback::RecordingPass pass;
	commands::Run run;
};

/// @return The passes' open runs, oldest first: made after the history, so gone before it at exit.
std::vector<PassRun>& pass_runs() {
	(void)history();
	static std::vector<PassRun> held;
	return held;
}

} // namespace

commands::Run& pass_run(playback::RecordingPass pass) {
	std::vector<PassRun>& runs = pass_runs();
	const auto at = std::ranges::find(runs, pass, &PassRun::pass);
	if (at != runs.end()) {
		return at->run;
	}
	return runs.emplace_back(PassRun{.pass = pass, .run = history().begin_run_behind(std::to_underlying(pass))}).run;
}

void end_pass_runs_before(playback::RecordingPass pass) {
	std::erase_if(pass_runs(), [&](const PassRun& open) {
		return std::to_underlying(open.pass) < std::to_underlying(pass); // dropping the handle ends the run
	});
}

void end_pass_runs() noexcept {
	pass_runs().clear(); // the wiped history holds none of their steps: ending each closes nothing
}

std::size_t pass_runs_open() noexcept {
	return pass_runs().size();
}

} // namespace deluge::model
