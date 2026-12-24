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
#include "model/edits/reversible_edit.h"
#include "model/song/song.h"
#include "modulation/action/action_type.h"
#include "playback/recording_pass.h"
#include "project/capture_stores.h"
#include "project/lane_write_scope.h"
#include "project/version_capture.h"

import std.compat;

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

Error in_structure_step(::Song& song, deluge::base::function_ref<Error()> write) {
	Error error = Error::NONE;
	project::CapturedVersions captured;
	const bool nested = project::capture_open() && project::capture_detail::recorded_write();
	if (nested) {
		// Inside an edit under way: the lanes are its frame's to note, so its step holds one pair per lane with the
		// before the edit found. The param managers are this write's own (a plain Edit shields them as its own to
		// record), noted here
		using Managers = project::StoreList<project::ClipParamRecords, project::BackedParamRecords>;
		project::BasicCapturedVersions<Managers> managers;
		{
			project::BasicVersionCapture<Managers> frame{song.project};
			error = write();
			managers = frame.take();
		}
		captured.of<project::ClipParamRecords>() = std::move(managers.of<project::ClipParamRecords>());
		captured.of<project::BackedParamRecords>() = std::move(managers.of<project::BackedParamRecords>());
	}
	else {
		project::VersionCapture frame{song.project};
		const project::LaneWriteScope scope{project::LaneWrite::Edit};
		error = write();
		captured = frame.take();
	}
	if (captured.empty()) {
		return error; // nothing changed: no step opens for it
	}
	if (Action* const step = structure_step()) {
		if (nested) {
			// The edit under way folds its lanes in after this: its lane record stands older than these pairs, so an
			// undo puts the managers back first and the lanes onto them
			hold_lane_record(*step, song);
		}
		record_pairs(*step, song, std::move(captured));
	}
	return error;
}

} // namespace deluge::edits
