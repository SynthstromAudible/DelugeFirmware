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
/// instrument in an owner record adds to an edit.

#include "bench/cases.h"
#include "instruments/classic/deluge_synth.h"
#include "plugin/state_handle.h"
#include "plugin/types/plugin_id.h"
#include "project/lane_write_scope.h"
#include "project/slot_writer.h"
#include "project/song.h"
#include <cstdint>
#include <optional>
#include <string>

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
			made->output_structure.write(id)->instrument.write() = project::InstrumentSlot{
			    .plugin = std::string(plugin::kDelugeInstrument.name),
			    .state = plugin::StateHandle::of<instruments::classic::DelugeSynth>({}),
			};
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
	if (std::optional<project::SlotWriter> slot = song.writeSlot(kSlot)) {
		slot->slot()->tick_magnitude = ++value_ & 0xF;
	}
}

} // namespace deluge::bench
