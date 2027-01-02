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
#pragma once
/// @file
/// @brief A transaction on a step for the lanes a gesture or a take writes: what it notes becomes the step's lane
/// pairs (project::ParamLaneRecords) when it ends.

#include "model/edits/recording.h"
#include "project/lane_write_scope.h"

import deluge.project.transaction;

class Action;
class Song;

namespace deluge::commands {
class Run;
} // namespace deluge::commands

namespace deluge::bridge {
struct LaneTarget;
} // namespace deluge::bridge

namespace deluge::edits {

/// @brief While it lives, the lanes written under it (and the other captured records, but the param managers, whose
///        lanes are this store's) are noted; when it ends, its step holds them as pairs, a recording pass's run commits
///        them into the pass's step (made by the first commit, behind newer steps after), or with no step of its own
///        the newest step does (fold_into_newest(): an arrangement record's, which opens no step). Writes under a
///        recorded scope only (an Edit's where no scope is open).
class LaneCapture {
public:
	LaneCapture(Action& step, ::Song& song);
	/// @brief Into @p run, a recording pass's records-behind run (model::pass_run()): the pass's step, a RECORD one.
	LaneCapture(commands::Run& run, ::Song& song);
	/// @brief With no step of its own: what it notes folds into the newest step.
	explicit LaneCapture(::Song& song);
	~LaneCapture();
	LaneCapture(const LaneCapture&) = delete;
	LaneCapture& operator=(const LaneCapture&) = delete;
	LaneCapture(LaneCapture&&) = delete;
	LaneCapture& operator=(LaneCapture&&) = delete;

	/// @brief Notes @p lane's value as it stands: a write made through a store resolved before the transaction opened
	/// is
	///        held too.
	void note(const bridge::LaneTarget& lane);

private:
	Action* step_;
	commands::Run* run_ = nullptr;
	::Song& song_;
	project::Transaction transaction_;
	RecordInto recording_;
	ParamStoresShield shield_;
	project::DefaultWriteScope scope_;
};

} // namespace deluge::edits
