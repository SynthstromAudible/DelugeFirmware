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
/// @brief The host's SongActions: the song's own actions, and the clear-song action they queue outside any tick.

#include "ui/scenes/bind/ports/song_actions.h"

namespace deluge::gui::shell_host {

/// @brief The host's SongActions: the song's own actions, each the legacy song menu's call.
[[nodiscard]] deluge::ui::scenes::bind::SongActions& song_actions();
/// @brief A stem export of the song's tracks begun, or its mixdown when the export settings ask for one: RECORD with
///        SAVE held, from the arranger.
void start_stem_export();

/// @brief Replace the song with a new default one now, tearing every UI down: CLEAR SONG's OK, which the song actions
///        queue for `runPendingSongActions`. Must not run inside a shell's tick.
void clearSong();

/// @brief Run what the song actions queued for outside any tick: the clear-song menu's OK. The app's drain calls it.
void runPendingSongActions();

/// @return Whether a song action is queued for `runPendingSongActions`.
[[nodiscard]] bool songActionsPending();

/// @brief Drop what the song actions queued, unrun: a spec that queued a clear over a song it owns.
void forgetPendingSongActions();

} // namespace deluge::gui::shell_host
