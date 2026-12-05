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

#include "base/function_ref.h"
#include "modulation/params/param_manager.h" // ParamManager (stored by value)
#include "project/backed_params.h"           // BackedParamKey
#include "util/containers.h"                 // deluge::fast_map
#include <cstdint>
#include <list>
#include <optional>
#include <variant>

class Clip;
class Drum;
class Song;
class Output;
class ParamManagerForTimeline;
class Sound;

namespace deluge::bridge {

/// @brief Whose params a backup holds: an output (a synth, a kit, an audio track) or a kit's drum, typed.
class BackupOwner {
public:
	BackupOwner(::Output& output) : owner_(&output) {}
	BackupOwner(::Drum& drum) : owner_(&drum) {}
	/// @param output An output, not null.
	BackupOwner(::Output* output) : owner_(output) {}
	/// @param drum A drum, not null.
	BackupOwner(::Drum* drum) : owner_(drum) {}

	/// @brief The output this owner is, or null for a drum.
	[[nodiscard]] ::Output* output() const;
	/// @brief The drum this owner is, or null for an output.
	[[nodiscard]] ::Drum* drum() const;

	/// @brief The owner's address once it is adopted into its song (bound to its record); nullopt before.
	[[nodiscard]] std::optional<project::OwnerId> adopted() const;
	/// @brief The owner's address whenever it has an id, adopted or not.
	[[nodiscard]] std::optional<project::OwnerId> any_id() const;
	/// @brief Whether @p other is this owner.
	[[nodiscard]] bool is(const BackupOwner& other) const { return owner_ == other.owner_; }

private:
	std::variant<::Output*, ::Drum*> owner_;
};

/// @brief The backup owner a sound is: its synth track, or its kit row.
/// @param sound A SoundInstrument or a SoundDrum.
/// @return The typed owner.
[[nodiscard]] BackupOwner backupOwnerOf(::Sound& sound);

/// @brief Parked ParamManagers, keyed by owner and clip id.
///
/// When a Clip or an owner is not currently holding its ParamManager live, the manager is stashed here so its
/// automation/state survives. An engine runtime cache, held by the engine Song (`::Song::live`). An owner is keyed by
/// its id once it is adopted into the song. Before that -- while a song or a preset is read, when ids are not yet the
/// ones the song will keep -- its backups wait in `pending`, keyed by the owner itself, and move into `map` when the
/// song adopts it (`adopt`).
///
/// The bulk-delete operations that cooperatively yield to the audio engine (`deleteBackedUpParamManagersForClip` and
/// the two `deleteAll…`) are on the ::Song controller.
/// @brief Where @p owner holds its clipless set: an output's, or a sound drum's; nullptr for another drum.
[[nodiscard]] ParamManagerForTimeline* cliplessSlotOf(BackupOwner owner);

struct ParamBackup {
	/// @brief The set held for exactly @p clip by @p owner (its clipless set for a null clip), handed over into
	/// @p stealInto when given.
	/// @return The set (or @p stealInto), or nullptr if none.
	ParamManager* getForExactClip(BackupOwner owner, const ::Clip* clip, ParamManager* stealInto = nullptr);

	/// @brief The set @p owner holds for @p clip, else its clipless set, else the first it holds for another clip.
	/// @return The set (or @p stealInto), or nullptr if none.
	ParamManager* getPreferablyWithClip(BackupOwner owner, const ::Clip* clip, ParamManager* stealInto = nullptr);

	/// @brief Hold @p paramManager's collections for (owner, clip): its clipless set for a null clip.
	void backUp(BackupOwner owner, const ::Clip* clip, ParamManagerForTimeline* paramManager,
	            bool shouldStealExpressionParamsToo = false);

	/// @brief Let go of every set @p owner holds.
	void deleteFor(BackupOwner owner);

	/// @brief A clip is gone for good: a set an owner holds for it becomes the owner's clipless set, replacing it.
	void clip_gone(::Song& song, uint32_t clipId);

	/// @brief Nothing: an owner holds its sets itself, whatever its id.
	void adopt(BackupOwner /*owner*/) {}

	/// @brief Visit every set @p owner holds: its clipless set (clip id nullopt), then each it holds for a clip.
	template <typename Visit>
	void forEachOf(BackupOwner owner, Visit visit) {
		if (ParamManagerForTimeline* clipless = cliplessSlotOf(owner);
		    clipless != nullptr && clipless->containsAnyMainParamCollections()) {
			visit(std::optional<uint32_t>{}, *clipless);
		}
		if (auto* held = heldOf(owner)) {
			for (auto& [clip, params] : *held) {
				visit(std::optional<uint32_t>{clip}, params);
			}
		}
	}

	/// @brief Visit every set every owner in @p song holds for a clip, with its owner.
	static void forEachHeld(::Song& song, deluge::base::function_ref<void(BackupOwner, uint32_t, ParamManager&)> visit);

	/// @brief Where @p owner holds sets for clips; nullptr for a drum other than a sound drum.
	[[nodiscard]] static std::list<std::pair<uint32_t, ParamManagerForTimeline>>* heldOf(BackupOwner owner);
};

} // namespace deluge::bridge
