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

#include "base/error.h"
#include "instruments/classic/sound_state.h"
#include "instruments/classic/source_constants.h"

import std.compat;

class Sound;
class SourceResources;

class Sample;

namespace deluge::bridge {

/// @brief Source @p source's ranges as the record holds them: what the runtime plays.
///
/// @param source The runtime source.
/// @return The source's ranges.
[[nodiscard]] std::vector<synth::SourceRange> rangesOf(const ::SourceResources& source);

/// @brief The take a recorder holds at @p path, or else the sample in memory there, or null: a lookup that never reads
///        the card. A recorder's own take wins over any other sample a file of that path left in memory.
[[nodiscard]] ::Sample* residentSample(std::string_view path);

/// @brief Make source @p s of @p sound play @p ranges, changing ranges in place: top notes, a sample range's zone,
/// loop points, transpose and cents (kept by sample ranges whatever the source's type). When they equal the source's
/// own, only the record is reseeded: a gesture that loaded files or reshaped the list itself records its result this
/// way. Kills no voices: a zone moves under a sounding note, as the marker editor moves it. A source with no range
/// takes one range with no file: its first, which an editor of its zone makes. A sample range given another file in
/// memory (residentSample) plays it, with the zone given (clamped to the file), its voices killed first.
///
/// @param sound  The sound.
/// @param s      The source index.
/// @param ranges The ranges to play.
/// @return Error::UNSPECIFIED when the list has another length, another file in a range that is not a sample range or
/// whose file is not in memory (a file read from the card is its gesture's own load), or a top note it moves does not
/// rise between its neighbours; Error::INSUFFICIENT_RAM when a first range could not be made.
Error applyRanges(::Sound& sound, int32_t s, const std::vector<synth::SourceRange>& ranges);

/// @brief Give @p sound's DX7 the patch @p patch: its 156 voice bytes, its engine mode and its random detune. Its
/// voices take the new bytes at the next block, as a menu edit does.
///
/// @param sound The DX7-mode sound.
/// @param patch The patch to give.
/// @return Error::UNSPECIFIED unless the sound is in DX7 mode; Error::INSUFFICIENT_RAM when its voice cannot be made.
Error applyDx7Patch(::Sound& sound, const deluge::instruments::classic::DxPatchState& patch);

} // namespace deluge::bridge
