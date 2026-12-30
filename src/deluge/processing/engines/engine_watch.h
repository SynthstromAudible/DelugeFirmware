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

#include "plugin/types/engine_view.h"
#include "project/param_address.h"

import std.compat;
import deluge.base.concurrency.observation;

/// @file
/// @brief The engine view's two ways across the tiers: the watch list down (which sound the screen draws), as a
/// `Publication` the render reads each block, and the watched sound's engine view up, one `Observation` publish a
/// render block (docs/dev/target_architecture.md §4.2, mechanisms 1 and 4).
namespace deluge::processing {

/// @brief Which sound the screen watches.
struct WatchList {
	project::OwnerId sound; ///< The watched sound's owner: a synth (instrument) or a sound drum (drum).
	uint8_t layer = 0;      ///< A float instrument's layer.
	bool any = false;       ///< Something is watched at all.
	uint32_t serial = 0;    ///< The watcher's count of its watches, echoed in each record made under this list.
	bool operator==(const WatchList&) const = default;
};

/// @brief [interaction] Watch @p w from the next render block.
void watch(const WatchList& w);

/// @brief The one slot the render's engine view goes up through: [audio] publishes, [task] takes.
[[nodiscard]] base::concurrency::Observation<plugin::EngineView>& engine_view_observation();

/// @brief [audio] The list this render block took, or none (nothing watched).
[[nodiscard]] const WatchList* watched();

/// @brief [audio] A render block starts: take the watch list, and the record reads not sounding, no engine, until
/// the watched sound renders.
void begin_engine_view_block();
/// @brief [audio] A render block ends: publish the record once.
void end_engine_view_block();

/// @brief [audio] This block's record, for the watched sound's render to fill.
[[nodiscard]] plugin::EngineView& engine_view_record();

/// @brief [audio] The record's age for @p voice, a block of @p frames: 0 the block a voice is first followed, then
/// its age at the start of each block after.
[[nodiscard]] uint32_t follow_voice(const void* voice, uint32_t frames);

} // namespace deluge::processing
