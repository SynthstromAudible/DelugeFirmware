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

/// @file
/// @brief Engine-facing edits of each owner's baselines (project/baselines.h): the model's change, and every
/// collection reading the owner's baselines published again.

#include "plugin/types/param.h"
#include "project/baselines.h"
#include "project/param_address.h"

#include <cstdint>

class Song;

namespace deluge::model {

/// @brief Make @p value the baseline of param @p id of @p owner in @p song (project::set_baseline): every clip's
/// value moves with it, and each collection reading the owner's baselines is published again, sharing its lanes.
void set_baseline(::Song& song, const project::OwnerId& owner, plugin::ParamId id, int32_t value);

/// @brief Make @p table @p owner's whole table of baselines (project::replace_baselines), then follow it
/// (follow_baselines()): every clip's value moves with each baseline that moved, its offsets kept, and each clip plays
/// the owner's routes it lacks. A MIDI clip's CCs it holds are republished, and send their new values as they play.
/// Only specs call it until Track Link (c-ii) does.
void move_baselines(::Song& song, const project::OwnerId& owner, project::DocBaselines table);

/// @brief After @p owner's baselines in @p song changed: republish each collection reading them, and have each cable
/// set take the owner's routes it lacks again (its patching followed at the next publish point).
void follow_baselines(::Song& song, const project::OwnerId& owner);

/// @brief After a load took every owner's baselines: each cable set takes the routes it lacks and is patched again, at
/// once.
void follow_all_baselines(::Song& song);

} // namespace deluge::model
