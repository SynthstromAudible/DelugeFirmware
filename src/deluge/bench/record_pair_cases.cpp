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
/// @brief The output record pair cases: a recorded edit's write of a synth output's name under a capture frame, and an
/// undo of the pair it leaves, on the identity path and on the path merging the parts back. The undo is the record
/// pairs' own work (the version chosen, the parts merged, the record restored), not the engine's projection of it.

#include "bench/cases.h"
#include "instruments/classic/deluge_synth.h"
#include "model/edits/recording.h"
#include "model/edits/write_recorder.h"
#include "plugin/state_handle.h"
#include "plugin/types/plugin_id.h"
#include "project/lane_write_scope.h"
#include "project/parts.h"
#include "project/song.h"
#include "project/unrecorded.h"

import std.compat;
import deluge.project.transaction;

namespace deluge::bench {
namespace {

/// The synth tracks of the song the cases write, and the one they use.
constexpr uint32_t kOutputs = 16;
constexpr uint32_t kOutput = kOutputs / 2;

/// A song of kOutputs synth tracks, each holding a default synth's state and a name. Built once.
project::Song& record_song() {
	static project::Song* song = [] {
		auto* made = new project::Song{};
		const project::LaneWriteScope scope{project::LaneWrite::Fresh};
		for (uint32_t id = 1; id <= kOutputs; ++id) {
			project::RecordWriter<project::DocOutput> output = made->output_structure.write(id, project::kUnrecorded);
			output->identity.write().name = "SYNTH";
			output->instrument.write() = project::InstrumentSlot{
			    .plugin = std::string(plugin::kDelugeInstrument.name),
			    .state = plugin::StateHandle::of<instruments::classic::DelugeSynth>({}),
			};
		}
		return made;
	}();
	return *song;
}

/// @brief The version @p song's output gives back on undo of the pair @p before, @p after: what RecordPairs chooses.
project::Shared<project::DocOutput> undone(project::Song& song, const project::Shared<project::DocOutput>& before,
                                           const project::Shared<project::DocOutput>& after) {
	const project::Shared<project::DocOutput> live = song.output_structure.version(kOutput);
	if (live == after || *live == *after) {
		return before;
	}
	std::expected<project::DocOutput, project::RestoreClash> merged = project::restore3(*before, *after, *live);
	return merged ? project::Shared<project::DocOutput>::make(std::move(*merged)) : live;
}

} // namespace

void OutputRecordCase::setup(std::size_t /*n*/) {
	(void)record_song();
}

void OutputRecordCase::block(std::size_t /*n*/) {
	project::Song& song = record_song();
	const char name = static_cast<char>('A' + (++value_ & 0xF));
	if (kind_ == OutputRecord::Capture) {
		project::Transaction transaction{song};
		{
			const edits::RecordInto recording = edits::RecordInto::nested(transaction);
			const project::LaneWriteScope scope{project::LaneWrite::Edit};
			song.output_structure.write(kOutput, edits::sink<project::OutputRecords>(song))
			    ->identity.write()
			    .name.back() = name;
		}
		const project::CapturedVersions taken = transaction.take();
		value_ += static_cast<int32_t>(taken.of<project::OutputRecords>().size());
		return;
	}
	// The pair a step holds: the record before and after a write of its name
	const project::Shared<project::DocOutput> before = song.output_structure.version(kOutput);
	{
		const project::LaneWriteScope scope{project::LaneWrite::Fresh};
		song.output_structure.write(kOutput, project::kUnrecorded)->identity.write().name.back() = name;
	}
	const project::Shared<project::DocOutput> after = song.output_structure.version(kOutput);
	if (kind_ == OutputRecord::UndoParts) {
		const project::LaneWriteScope scope{project::LaneWrite::Runtime};
		song.output_structure.write(kOutput, project::kUnrecorded)->arrangement.write().muted_in_arrangement =
		    (value_ & 1) != 0;
	}
	const project::LaneWriteScope scope{project::LaneWrite::Undo};
	song.output_structure.restore(kOutput, undone(song, before, after), project::kUnrecorded);
}

} // namespace deluge::bench
