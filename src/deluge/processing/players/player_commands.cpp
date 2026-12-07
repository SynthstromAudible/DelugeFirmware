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

#include "processing/players/player_commands.h"
#include "model/song/song.h"
#include "modulation/params/param_collection.h"
#include "processing/engines/audio_engine.h"
#include "processing/players/binding.h"
#include "util/spsc_ring.h"

namespace deluge::players {

namespace {
/// Room for a block's knob, CC and cable turns across the song.
constexpr std::size_t kPlayerCommands = 64;
deluge::util::SpscRing<PlayerCommand, kPlayerCommands> g_commands;
} // namespace

bool postPlayerCommand(const PlayerCommand& command) {
	if (g_commands.try_push(command)) {
		return true;
	}
	// Full: apply what is queued, then this, with the render held off, so they land in order
	AudioExcludedSection section;
	if (currentSong != nullptr) {
		applyPlayerCommands(*currentSong);
	}
	if (g_commands.try_push(command) && currentSong != nullptr) {
		applyPlayerCommands(*currentSong);
	}
	return false;
}

void postPlayed(ParamCollection& collection, int32_t key, PlayerCommand::Kind kind, int32_t value, uint32_t overriding,
                bool keeps_interpolation) {
	Binding* binding = collection.binding();
	if (binding == nullptr) {
		return;
	}
	const PlayerCommand command{.kind = kind,
	                            .collection = &collection,
	                            .serial = collection.serial(),
	                            .key = key,
	                            .value = value,
	                            .overriding = overriding,
	                            .keeps_interpolation = keeps_interpolation};
	// Applied now, with the render held off, so what the interaction tier reads next (the value shown, the next
	// edit's old value) is what plays; the render plays it from its next block
	AudioExcludedSection section;
	binding->apply(command);
}

bool popPlayerCommand(PlayerCommand& command) {
	return g_commands.try_pop(command);
}

} // namespace deluge::players
