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
/// @brief Each track's baselines as a song saving param layers saves them, under #5425's names: a sound's
/// `presetPatchedParams` and `presetUnpatchedParams`, `presetPatchCables` and `presetPatchCablePolarities` keyed by
/// route (`destination.source[.source]`), a kit's or audio track's `presetUnpatchedParams`, a MIDI track's
/// `presetMidiValues` keyed `p<cc>`. A baseline of 0 (a route's: amount 0, bipolar) is left out: one a file does not
/// hold reads as that.

#include "base/error.h"
#include "definitions_cxx.hpp"
#include "project/baselines.h"
#include "project/containers.h"
#include "project/param_address.h"

#include <cstdint>
#include <map>
#include <optional>

class Deserializer;
class Drum;
class Output;
class Serializer;
class Song;

namespace deluge::bridge {

/// @brief Which baselines a track element holds.
enum class BaselineHolder : uint8_t {
	SOUND,  ///< a synth's or a sound drum's: patched and unpatched params, and cable routes
	GLOBAL, ///< a kit's or an audio track's: its global effectable's params
	MIDI,   ///< a MIDI track's: its CCs
};

/// @brief The layers a song file being read saves: the baselines each track element read holds, by the element's
/// holder (its Sound for a synth or sound drum, else its Output), until the load gives them to their owners
/// (installBaselines).
struct LayeredRead {
	/// @brief How the song's lanes hold their values.
	enum class LaneForm : uint8_t {
		Offsets,  ///< ours: each lane an offset from its owner's baseline
		Absolute, ///< #5425's: each lane its clip value, made an offset once the baselines are taken
	};
	std::map<const void*, project::DocBaselines> by_holder;
	/// @brief What each holder's tables named, by holder, for a #5425 song (which names its baselines in part).
	std::map<const void*, project::NamedBaselines> named_by_holder;
	LaneForm form{LaneForm::Offsets};
	/// @brief What a leaf the read could not hold failed with (a curve memory cannot hold); the load returns it.
	Error failure{Error::NONE};
};

/// @brief The owner of @p output's baselines, once it has its id.
[[nodiscard]] std::optional<project::OwnerId> baselineOwnerOf(const Output& output);
/// @brief The owner of @p drum's baselines, once it has its id.
[[nodiscard]] std::optional<project::OwnerId> baselineOwnerOf(const Drum& drum);

/// @brief Write the baselines of @p owner, a @p holder track element, as members of the element being written, when
/// @p out writes param layers.
void writeBaselines(Serializer& out, const ::Song& song, std::optional<project::OwnerId> owner, BaselineHolder holder);

/// @brief Read @p tagName into the baselines of @p key when it is one of @p holder's baseline tags and the song being
/// read saves layers (Deserializer::layeredRead); the tag is then passed.
/// @return Whether @p tagName was a baseline tag (read, or passed over in a song with no layers).
bool readBaselineTag(Deserializer& in, char const* tagName, const void* key, BaselineHolder holder);

/// @brief Give each track the baselines @p read holds for it, as its owner's (project::Baselines), once the song's
/// outputs and drums have their ids.
/// @return What each owner's tables named (project::take_baselines' rules for a #5425 song).
project::model_map<project::OwnerId, project::NamedBaselines> installBaselines(::Song& song, LayeredRead& read);

} // namespace deluge::bridge
