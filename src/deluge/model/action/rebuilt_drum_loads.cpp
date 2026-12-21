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
#include "model/action/rebuilt_drum_loads.h"
#include "definitions_cxx.hpp"
#include "model/action/reversion.h"
#include "model/instrument/kit.h"
#include "model/song/song.h"
#include "runtime/app_loop.h"
#include "storage/audio/async_sample_load.h"
import std.compat;

namespace deluge::model {

RebuiltDrumLoads rebuiltDrumLoads;

void RebuiltDrumLoads::note(::Kit& kit) {
	if (song_ != currentSong) {
		owed_.clear(); // another song's kits load with that song
		load_.reset();
		song_ = currentSong;
	}
	const uint32_t id = kit.id().value_or(0);
	if (id == 0 || std::ranges::contains(owed_, id) || (load_ && loading_ == id)) {
		return;
	}
	owed_.push_back(id);
	deluge::runtime::appLoop.request(reversion.jobId);
}

bool RebuiltDrumLoads::start_next() {
	while (!owed_.empty()) {
		const uint32_t id = owed_.front();
		owed_.erase(owed_.begin());
		Output* output = currentSong != nullptr ? currentSong->outputForId(id) : nullptr;
		if (output == nullptr || output->type != OutputType::KIT) {
			continue; // the kit went; its drums with it
		}
		load_.emplace(deluge::storage::AsyncSampleLoad::forOutput(*output, nullptr));
		loading_ = id;
		loading_kit_ = static_cast<const ::Kit*>(output);
		return true;
	}
	return false;
}

deluge::runtime::Micros RebuiltDrumLoads::routine() {
	if (song_ != currentSong) {
		owed_.clear();
		load_.reset();
		song_ = currentSong;
	}
	while (load_ || start_next()) {
		// The kit is found again by its id: a load holds its pointer only while the song still holds that kit
		if (currentSong->outputForId(loading_) != loading_kit_) {
			load_.reset();
			continue;
		}
		using State = deluge::storage::AsyncSampleLoad::State;
		if (load_->tick().state == State::Loading) {
			return load_->nextTickUs();
		}
		load_.reset(); // loaded, or given up: a sample that never came leaves its range empty, as a song's load does
	}
	return deluge::runtime::kNever;
}

} // namespace deluge::model
