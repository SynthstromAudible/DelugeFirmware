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
#include "model/edits/structure_write.h"

#include "base/error.h"
#include "base/function_ref.h"
#include "definitions_cxx.hpp"
#include "model/action/action.h"
#include "model/action/action_logger.h"
#include "model/edits/recording.h"
#include "model/edits/reversible_edit.h"
#include "model/song/song.h"
#include "modulation/action/action_type.h"
#include "playback/recording_pass.h"
#include "project/capture_stores.h"
#include "project/lane_write_scope.h"

import std.compat;
import deluge.project.transaction;

namespace deluge::edits {

Action* structure_step() {
	Action* step = actionLogger.firstAction[BEFORE];
	if (step != nullptr && step->openForAdditions) {
		return step;
	}
	const ActionType type = actionLogger.getParameterChangeActionType();
	return type == ActionType::RECORD ? actionLogger.step_for(type, playback::current_pass())
	                                  : actionLogger.getNewAction(type, ActionAddition::ALLOWED);
}

Error in_structure_step(::Song& song, deluge::base::function_ref<StructureWrite()> write) {
	if (const project::Transaction* open = recording_past_shields();
	    open != nullptr && &open->model() == &song.project) {
		StructureWrite done;
		{
			const PastShields<project::ClipParamRecords, project::BackedParamRecords> managers;
			done = write();
		}
		if (done.changed) {
			(void)structure_step(); // the edit's transaction folds into it where the edit opens no step of its own
		}
		return done.error;
	}
	StructureWrite done;
	project::CapturedVersions captured;
	{
		project::Transaction transaction{song.project};
		{
			const RecordInto recording = RecordInto::nested(transaction);
			const project::LaneWriteScope scope{project::LaneWrite::Edit};
			done = write();
		}
		captured = transaction.take();
	}
	if (captured.empty()) {
		return done.error; // nothing changed: no step opens for it
	}
	if (Action* const step = structure_step()) {
		record_pairs(*step, song, std::move(captured));
	}
	return done.error;
}

} // namespace deluge::edits
