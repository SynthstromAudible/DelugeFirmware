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

class AudioOutput;
class Instrument;
class Output;
class Song;

namespace deluge::model {

/// @brief [interaction] Puts @p now on @p old's track in @p song: the instruments' clips, instances, bindings and the
///        track's own state go to @p now, which takes @p old's place in the records and the list, and @p old is handed
///        in to the pool for the step that holds the replace (the pool settles it once none does). The clips' records
///        name @p now's track. @p now must be off the list (in the pool or nowhere); neither may be a kit.
/// @param keep_rows_with_midi_input The clips' rows with a learned MIDI input stay rows of their clips.
void replace_track_records(::Song& song, ::Instrument& old, ::Instrument& now, bool keep_rows_with_midi_input = true);

/// @brief [interaction] Puts @p now, an audio output off the list (in the pool or nowhere), on @p old's track in
///        @p song: the track's place, state and instances go to it, a track it records from follows it, and @p old is
///        handed in to the pool for the step that holds the replace. @p old has no clips (a convert to audio removes
///        its one clip first).
void replace_track_with_audio(::Song& song, ::Output& old, ::AudioOutput& now);

} // namespace deluge::model
