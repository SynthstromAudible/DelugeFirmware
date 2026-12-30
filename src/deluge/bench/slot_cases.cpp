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

/// @file
/// @brief The slot record cases: a synth track's instrument slot found by its id, and one write of its record with and
/// without a held version. The write is the record's, not a setting's rules: the case times what holding the
/// instrument in an owner record adds to an edit. Beside them, the first held write of a clip's param manager.

#include "bench/cases.h"
#include "instruments/classic/deluge_synth.h"
#include "plugin/state_handle.h"
#include "plugin/types/plugin_id.h"
#include "project/clip_params.h"
#include "project/lane_write_scope.h"
#include "project/param_automation.h"
#include "project/slot_writer.h"
#include "project/song.h"
#include "project/unrecorded.h"
import std.compat;

namespace deluge::bench {
namespace {

/// The synth tracks of the song the cases read and write, and which of them they use.
constexpr uint32_t kSlotOutputs = 16;
constexpr project::SlotAddress kSlot{.kind = project::SlotAddress::Kind::OUTPUT, .id = kSlotOutputs / 2};

/// A song of kSlotOutputs synth tracks, each holding a default synth's state. Built once.
project::Song& slot_song() {
	static project::Song* song = [] {
		auto* made = new project::Song{};
		const project::LaneWriteScope scope{project::LaneWrite::Fresh};
		for (uint32_t id = 1; id <= kSlotOutputs; ++id) {
			made->output_structure.write(id, project::kUnrecorded)->instrument.write() = project::InstrumentSlot{
			    .plugin = std::string(plugin::kDelugeInstrument.name),
			    .state = plugin::StateHandle::of<instruments::classic::DelugeSynth>({}),
			};
		}
		return made;
	}();
	return *song;
}

/// The cables each clip manager holds, and the clip the param store case writes.
constexpr uint32_t kParamStoreCables = 8;
constexpr uint32_t kParamStoreClip = kSlotOutputs / 2;

/// A song of kSlotOutputs clip param managers, each holding kParamStoreCables cables with a depth lane each. Built
/// once.
project::Song& param_store_song() {
	static project::Song* song = [] {
		auto* made = new project::Song{};
		const project::LaneWriteScope scope{project::LaneWrite::Fresh};
		for (uint32_t id = 1; id <= kSlotOutputs; ++id) {
			project::DocParamManager manager;
			for (uint32_t c = 0; c < kParamStoreCables; ++c) {
				const plugin::ParamId depth{c + 1};
				manager.cables.push_back({.depth = depth});
				manager.cable_depths.push_back({.depth = depth});
			}
			made->clip_params.put(id, std::move(manager), project::kUnrecorded);
		}
		return made;
	}();
	return *song;
}

} // namespace

void SlotRecordCase::setup(std::size_t /*n*/) {
	(void)slot_song();
}

void SlotRecordCase::block(std::size_t /*n*/) {
	project::Song& song = slot_song();
	if (kind_ == SlotRecord::Read) {
		const project::InstrumentSlot* slot = song.resolveSlot(kSlot);
		value_ += slot != nullptr ? slot->tick_magnitude : 0;
		return;
	}
	const project::LaneWriteScope scope{project::LaneWrite::Fresh};
	// What an undo step will hold of the record, dropped as the block ends
	const project::Shared<project::DocOutput> held = kind_ == SlotRecord::WriteHeld
	                                                     ? song.output_structure.version(kSlot.id)
	                                                     : project::Shared<project::DocOutput>{};
	if (std::optional<project::SlotWriter> slot = song.write_slot(kSlot, project::kUnrecorded)) {
		slot->slot()->tick_magnitude = ++value_ & 0xF;
	}
}

void ParamStoreWriteHeldCase::setup(std::size_t /*n*/) {
	(void)param_store_song();
}

void ParamStoreWriteHeldCase::block(std::size_t /*n*/) {
	project::Song& song = param_store_song();
	const project::LaneWriteScope scope{project::LaneWrite::Fresh};
	// What an undo step holds of the manager, dropped as the block ends
	const project::Shared<project::DocParamManager> held = song.clip_params.by_id.version(kParamStoreClip);
	song.clip_params.write(kParamStoreClip, project::kUnrecorded).cables[0].polarity = ++value_ & 1;
}

} // namespace deluge::bench
