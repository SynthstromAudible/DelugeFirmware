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

#include "project/reverb_settings.h"
#include "project/song_settings.h"

class Song;

namespace deluge::bridge {

/// @brief [interaction] The runtime follows @p song's settings, changed from @p before: the sync-scaling clip, and for
///        the current song the clock (PlaybackHandler::follow_settings) and the engine's reverb.
void project_song_settings(::Song& song, const project::SongSettings& before);

/// @brief [interaction] The engine's reverb takes each part of @p after that differs from @p before. Its sidechain
///        fields only where they changed: on auto, another owner's may be playing.
void project_reverb(const project::ReverbSettings& before, const project::ReverbSettings& after);

} // namespace deluge::bridge
