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

#include "project/shared.h"

import std.compat;
import deluge.serialization.schema;

import deluge.music.core;

namespace deluge::project {

/// @brief The song's key and its user scale: what a scale change writes, undone as one record (ScaleRecord).
struct SongKey {
	music::Key key;
	music::PitchClassSet user_scale; ///< empty when none is defined
	bool operator==(const SongKey& other) const = default;
};

/// @brief What runs before the song's key is written: a transaction (transaction.cppm) keeps the copy it is given.
struct SongKeyNoted {
	void (*note)(const std::monostate& key, const Shared<SongKey>& before, void* context){nullptr};
	void* context{nullptr};
	/// @return Whether note() keeps the key as it stands: a transaction that has not noted it yet. Null keeps it.
	bool (*wants)(const std::monostate& key, void* context){nullptr};
};

/// @brief Scale/key settings of a song: the current key (root note + mode notes), which preset scales are
/// disabled, the user-defined scale, and the mapper that computes note remappings on a scale change.
/// A component of deluge::project::Song. The key and the user scale are the song's key record (ScaleRecord): a write of
/// either outside a load or a new song's setup goes through Song::write_song_key, which notes it first. The fields stay
/// public for their readers (the schema binds them, and some 175 sites read the key).
struct ScaleSettings {
	deluge::music::Key key;
	deluge::music::ScaleSet disabled_scales; ///< the presets the song does not offer
	/// The song's user scale (empty when none is defined). Saved as `scales.user`; main's XML holds it as `userScale`.
	deluge::music::PitchClassSet user_scale_notes;
	/// Computes per-note remappings when the scale changes; effectively private state of that path.
	deluge::music::ScaleMapper scale_mapper;
	/// Keys a document held here that this firmware does not know, written back unchanged.
	serialization::schema::Extras extras;

	/// @brief Whether a user scale is currently defined.
	[[nodiscard]] bool hasUserScale() const { return !user_scale_notes.empty(); }
	/// @return The key and the user scale, as the song's key record (ScaleRecord) holds them.
	[[nodiscard]] SongKey song_key() const { return {.key = key, .user_scale = user_scale_notes}; }

	/// @brief Equal when the persistent fields are; the mapper's transition state is runtime.
	bool operator==(const ScaleSettings& other) const {
		return key == other.key && disabled_scales == other.disabled_scales
		       && user_scale_notes == other.user_scale_notes && extras == other.extras;
	}
};

/// @brief The key a song has before its file sets one: the first built-in scale (major) on root 0. A loaded song keeps
///        it where its file gives no key it can read.
[[nodiscard]] inline music::Key new_song_key() {
	const music::ScaleRegistry& scales = music::built_in_scales();
	return {.mode = scales.get(music::ScaleRegistry::first()).steps, .root = 0};
}

} // namespace deluge::project
