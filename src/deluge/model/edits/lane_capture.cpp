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
#include "model/edits/lane_capture.h"
#include "model/edits/write_recorder.h"

#include "base/error.h"
#include "model/action/action_logger.h"
#include "model/action/history.h"
#include "model/edits/recording.h"
#include "model/edits/reversible_edit.h"
#include "model/project_bridge/lane_target.h"
#include "model/song/song.h"
#include "modulation/action/action_type.h"
#include "project/lane_write_scope.h"
#include "project/param_address.h"
#include "project/param_automation.h"

import std.compat;
import deluge.commands.history;
import deluge.commands.steps;

namespace deluge::edits {

LaneCapture::LaneCapture(Action& step, ::Song& song)
    : step_{&step}, song_{song}, transaction_{song.project}, recording_{RecordInto::nested(transaction_)},
      shield_{song.project}, scope_{project::LaneWrite::Edit} {
}

LaneCapture::LaneCapture(commands::Run& run, ::Song& song)
    : step_{nullptr}, run_{&run}, song_{song}, transaction_{song.project}, recording_{RecordInto::nested(transaction_)},
      shield_{song.project}, scope_{project::LaneWrite::Edit} {
}

LaneCapture::LaneCapture(::Song& song)
    : step_{nullptr}, song_{song}, transaction_{song.project}, recording_{RecordInto::nested(transaction_)},
      shield_{song.project}, scope_{project::LaneWrite::Edit} {
}

LaneCapture::~LaneCapture() {
	try {
		if (step_ != nullptr) {
			record_pairs(*step_, song_, transaction_.take());
		}
		else if (run_ != nullptr) {
			// No room for the pass's step: the newest holds the pairs, as a take with no step of its own did
			const std::expected<commands::StepId, Error> step =
			    model::history().commit(std::move(transaction_), run_, commands::NoStep::FoldIntoNewest);
			if (!step) {
				actionLogger.note_record_failed();
			}
			else if (*step != commands::kNoStep) {
				model::label_step(*step, ActionType::RECORD);
			}
		}
		else {
			fold_into_newest(song_, transaction_.take());
		}
	} catch (...) {
		actionLogger.note_record_failed();
	}
}

void LaneCapture::note(const bridge::LaneTarget& lane) {
	const std::optional<project::ParamAddress> address = bridge::address_of(lane);
	if (!address) {
		return;
	}
	if (const project::DocAutoParam* doc = bridge::doc_of(lane)) {
		song_.project.note_lane(*address, *doc, deluge::edits::recorder());
	}
}

} // namespace deluge::edits
