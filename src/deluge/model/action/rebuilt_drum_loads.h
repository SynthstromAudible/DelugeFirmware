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

#include "runtime/app_loop.h"
#include "storage/audio/async_sample_load.h"

import std.compat;

class Kit;
class Song;

namespace deluge::model {

/// @brief The samples of drums an undo or redo rebuilt, read in after it: the reversion binds only what is in memory,
///        so it never waits on the card, and a rebuilt drum plays once its samples arrive. One kit's load at a time,
///        each kit found again by its id at every tick (an edit may take the kit away meanwhile; a song swap drops
///        them all). Ticked by the reversion's job.
class RebuiltDrumLoads {
public:
	/// @brief @p kit's rebuilt drums load their samples after the reversion that rebuilt them; wakes the job.
	void note(::Kit& kit);
	/// @return Whether a load is owed or running.
	[[nodiscard]] bool pending() const { return load_.has_value() || !owed_.empty(); }
	/// @brief Advance the loads as far as they go without waiting.
	/// @return When the job should run again (app loop µs), runtime::kNever when nothing is left.
	deluge::runtime::Micros routine();

private:
	/// @brief Start the next owed kit's load, dropping one the song no longer holds. False when none is left.
	bool start_next();

	::Song* song_{nullptr};
	std::vector<uint32_t> owed_{};
	std::optional<deluge::storage::AsyncSampleLoad> load_{};
	uint32_t loading_{0};
	const ::Kit* loading_kit_{nullptr};
};

extern RebuiltDrumLoads rebuiltDrumLoads;

} // namespace deluge::model
