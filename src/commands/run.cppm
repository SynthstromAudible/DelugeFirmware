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

/// @file
/// @brief A run of writes that is one step while that step is the newest.
export module deluge.commands.run;

import std;
import deluge.commands.steps;

export namespace deluge::commands {

/// @brief A run of writes that is one step while that step is the newest: a knob turn, a gesture, a recording pass.
///        Dropping the handle ends it; so does any other step opening, except a recording pass's. A run whose step
///        another opening closed opens a new step at its next commit, and holds that one.
class Run {
public:
	/// @brief A run of @p steps, in @p state (Steps::begin_run's): what the history's begin_run() gives.
	Run(Steps& steps, RunState state) noexcept : steps_{&steps}, state_{state} {}
	Run(Run&& other) noexcept;
	Run& operator=(Run&& other) noexcept;
	Run(const Run&) = delete;
	Run& operator=(const Run&) = delete;
	~Run();

	/// @brief Ends the run: its step takes nothing more. Once; after that, and on a moved-from run, nothing.
	void end();
	/// @return Whether it is a recording pass's: it may record into its step behind newer ones.
	[[nodiscard]] bool records_behind() const noexcept { return state_.records_behind; }
	/// @return The run's state, for @p steps to commit into, while the run is of @p steps and not ended; else null.
	[[nodiscard]] RunState* state_for(const Steps& steps) noexcept { return steps_ == &steps ? &state_ : nullptr; }
	[[nodiscard]] const RunState* state_for(const Steps& steps) const noexcept {
		return steps_ == &steps ? &state_ : nullptr;
	}

private:
	Steps* steps_; ///< the store its step is in; null once it ended
	RunState state_;
};

Run::Run(Run&& other) noexcept : steps_{std::exchange(other.steps_, nullptr)}, state_{other.state_} {
}

Run& Run::operator=(Run&& other) noexcept {
	if (this != &other) {
		end();
		steps_ = std::exchange(other.steps_, nullptr);
		state_ = other.state_;
	}
	return *this;
}

Run::~Run() {
	end();
}

void Run::end() {
	if (Steps* const steps = std::exchange(steps_, nullptr); steps != nullptr) {
		steps->end_run(state_);
	}
}

} // namespace deluge::commands
