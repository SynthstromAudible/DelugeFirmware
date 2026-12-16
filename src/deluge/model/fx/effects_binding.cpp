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

#include "model/fx/effects_binding.h"
#include "definitions_cxx.hpp"
#include "effects/chain_core.h"
#include "effects/state.h"
#include "libdeluge/system.h" // AudioExcludedSection
#include "model/song/song.h"
#include "modulation/sidechain/sidechain.h"
#include "modulation/sync.h"
#include "storage/flash_storage.h"
#include "util/structural_edit_probe.h"
#include <cstddef>
#include <cstdint>
#include <optional>

namespace deluge::model {

deluge::effects::SongDefaults songDefaults(int32_t tick_magnitude) {
	return {.delay_sync_level = static_cast<SyncLevel>(8 - tick_magnitude),
	        .sidechain = modulation::default_sidechain_state(tick_magnitude)};
}

deluge::effects::SongDefaults songDefaults() {
	// The song being loaded, or else the current one; with none, the stored default magnitude
	const Song* song = preLoadedSong != nullptr ? preLoadedSong : currentSong;
	return songDefaults(song != nullptr ? song->project.transport.input_tick_magnitude()
	                                    : FlashStorage::defaultMagnitude);
}

EffectsBinding::EffectsBinding() {
	own_ = deluge::effects::with_song_defaults(own_, songDefaults());
	render_effects_ = own_; // nothing renders this owner yet
}

void EffectsBinding::store(const deluge::effects::EffectStates& next) {
	bound_ = nullptr;
	own_ = next;
}

void EffectsBinding::bind(const deluge::effects::EffectStates* record) {
	if (record == nullptr && bound_ != nullptr) {
		own_ = *bound_; // the record goes: its settings stay here
	}
	bound_ = record;
}

void EffectsBinding::project(deluge::effects::ChainCore& core, std::size_t delayReserve,
                             std::optional<ModFXParam> modFXParam) {
	deluge::effects::CoreChange change = core.prepare(effects());
	{
		AudioExcludedSection section; // the render reads the copy, the ring, the grain's blocks and the delay's arena
		render_effects_ = effects();
		if (modFXParam) {
			render_mod_fx_param_ = *modFXParam;
		}
		core.commit(render_effects_, change, delayReserve);
		noteStructuralEdit(StructuralContainer::MOD_FX_RING);
		noteStructuralEdit(StructuralContainer::GRAIN_BLOCK);
		noteStructuralEdit(StructuralContainer::DELAY_TAPE);
	}
	core.finish(change);
}

} // namespace deluge::model
