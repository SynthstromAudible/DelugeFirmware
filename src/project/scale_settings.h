/*
 * Copyright © 2024 Synthstrom Audible Limited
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

#include "music/musical_key.h"
#include "music/pitch_class_set.h"
#include "music/preset_scales.h"
#include "music/scale_mapper.h"
#include "serialization/schema/extras.h"
#include <bitset>

namespace deluge::project {

/// @brief Scale/key settings of a song: the current key (root note + mode notes), which preset scales are
/// disabled, the user-defined scale, and the mapper that computes note remappings on a scale change.
/// A component of deluge::project::Song.
struct ScaleSettings {
	deluge::music::MusicalKey key;
	std::bitset<deluge::music::NUM_PRESET_SCALES> disabled_preset_scales;
	/// The song's user scale (empty when none is defined). Serialized as the "userScale" tag.
	deluge::music::PitchClassSet user_scale_notes;
	/// Computes per-note remappings when the scale changes; effectively private state of that path.
	deluge::music::ScaleMapper scale_mapper;
	/// Keys a document held here that this firmware does not know, written back unchanged.
	serialization::schema::Extras extras;

	/// @brief Whether a user scale is currently defined.
	[[nodiscard]] bool hasUserScale() const { return !user_scale_notes.empty(); }

	/// @brief Equal when the persistent fields are; the mapper's transition state is runtime.
	bool operator==(const ScaleSettings& other) const {
		return key == other.key && disabled_preset_scales == other.disabled_preset_scales
		       && user_scale_notes == other.user_scale_notes && extras == other.extras;
	}
};

} // namespace deluge::project
