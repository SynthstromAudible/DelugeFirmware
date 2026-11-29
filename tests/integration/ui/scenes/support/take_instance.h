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

#include "model/channel/instance_copy.h"
#include "model/clip/clip.h"
#include "model/output.h"
#include "model/song/song.h"

/// A take recording into the arrangement, as the specs set one up: its instance placed through the take's working copy,
/// as Song::placeFirstInstancesOfActiveClips() places it, and ended afterwards so no copy outlives the spec.
namespace deluge::ui::scenes::spec {

/// @brief @p clip's take instance at the arrangement's start on @p output, in the store too.
inline void begin_take(::Song& song, Output& output, Clip& clip) {
	(void)deluge::channel::begin_take_instance(output, clip, 0, clip.loopLength());
	deluge::channel::commit_instance_copies(song);
}

/// @brief The take on @p output ends: its copy is released and its added ids forgotten.
inline void end_take(::Song& song, Output& output) {
	deluge::channel::end_take_instances(output);
	deluge::channel::commit_instance_copies(song);
	deluge::channel::forget_take_added(output);
}

} // namespace deluge::ui::scenes::spec
