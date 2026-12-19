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

#include "model/instrument/drum_build.h"

#include "base/error.h"
#include "definitions_cxx.hpp"
#include "instruments/classic/deluge_synth.h"
#include "memory/general_memory_allocator.h"
#include "model/drum/drum.h"
#include "model/instrument/kit.h"
#include "model/project_bridge/arp_bridge.h"
#include "model/project_bridge/controls_bridge.h"
#include "model/song/song.h"
#include "processing/sound/sound_drum.h"
#include "project/doc_drum.h"
#include "project/topology/ids.h"
#include "storage/storage_manager.h"

import std;

namespace deluge::model {

namespace {

/// Frees a drum createNewDrum made, at its most derived object's address.
void discard(Drum* drum) {
	void* memory = dynamic_cast<void*>(drum);
	drum->~Drum();
	delugeDealloc(memory);
}

} // namespace

std::expected<Drum*, Error> build_drum(::Song& song, ::Kit& kit, project::KitRowId id) {
	const project::DocDrum* record = song.project.drum_structure.find(std::to_underlying(id));
	if (record == nullptr) {
		return std::unexpected(Error::BUG);
	}
	Drum* drum = StorageManager::createNewDrum(record->identity->drum_type);
	if (drum == nullptr) {
		return std::unexpected(Error::INSUFFICIENT_RAM);
	}
	drum->setId(std::to_underlying(id));
	drum->kit = &kit;
	if (record->arp) {
		bridge::applyArpRecord(drum->arpSettings, *record->arp, record->identity->drum_type != DrumType::SOUND);
	}
	if (record->identity->drum_type == DrumType::SOUND && record->instrument) {
		auto& sound = static_cast<Sound&>(*static_cast<SoundDrum*>(drum));
		const auto* state = record->instrument->state.as<instruments::classic::DelugeSynth>();
		if (state != nullptr) {
			if (Error error = sound.play_record(*state, record->instrument->routing); error != Error::NONE) {
				discard(drum);
				return std::unexpected(error);
			}
		}
		bridge::applyControls(sound, *record->controls);
	}
	if (!song.bind_drum_record(*drum)) {
		discard(drum);
		return std::unexpected(Error::BUG);
	}
	return drum;
}

} // namespace deluge::model
