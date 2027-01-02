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

#include "model/edits/take_edits.h"

#include "base/error.h"
#include "memory/heaps.h"
#include "model/action/action_logger.h"
#include "model/action/history.h"
#include "model/edits/edit.h"
#include "model/edits/recording.h"
#include "model/edits/reversible_edit.h"
#include "model/edits/write_recorder.h"
#include "modulation/action/action_type.h"
#include "playback/recording_pass.h"
#include "project/capture_stores.h"
#include "project/lane_write_scope.h"
#include "project/shared.h"

import std.compat;
import deluge.base.contract;
import deluge.commands.history;
import deluge.commands.steps;
import deluge.project.takes;
import deluge.project.transaction;

using namespace deluge::site::literals;

namespace deluge::edits {

std::expected<Inverse, Error> MarkTake::apply(Context& ctx) {
	project::TakeStore& takes = ctx.model.takes;
	if (!mark_) {
		if (takes.contains(key_)) {
			takes.erase(key_, sink<project::TakeRecords>(ctx.model));
		}
		return Inverse{};
	}
	if (const project::TakeMark* now = takes.find(key_); now == nullptr || *now != *mark_) {
		*takes.write(key_, sink<project::TakeRecords>(ctx.model)) = *mark_;
	}
	return Inverse{};
}

std::expected<Inverse, Error> ClaimListing::apply(Context& ctx) {
	if (!ctx.model.clip_places.holds(clip_)) {
		return std::unexpected(Error::BUG);
	}
	// Noted as if the place were made now: the step's pair lists the clip on redo, and takes it out on undo
	const project::ClipPlaceRecords::Noted noted = sink<project::ClipPlaceRecords>(ctx.model);
	if (noted.note != nullptr) {
		noted.note(clip_, project::Shared<project::ClipPlace>{}, noted.context);
	}
	return Inverse{};
}

Error apply_in_pass(Context& ctx, ReversibleEdit& edit, playback::RecordingPass pass) {
	contract::check(!memory::onRenderTier(), "TkRn a pass's write on the render tier"_f); // it may make the pass's run
	contract::check(edit.versioned(), "TkVs a pass's write whose undo is not its versions"_f);
	if (!edit.versioned()) {
		return Error::BUG;
	}
	if (!actionLogger.may_open_step(ActionType::RECORD)) {
		// No step may hold it (the arrangement records): unrecorded, and with no commit of the recording before it, as
		// an apply makes: a take's own commit writes this, and committing again would hand its clips in again
		const std::expected<Inverse, Error> unrecorded = [&] {
			const RecordNothing recording{ctx.model};
			const project::LaneWriteScope scope{project::LaneWrite::Edit};
			return edit.apply(ctx);
		}();
		return unrecorded ? Error::NONE : unrecorded.error();
	}
	project::Transaction transaction{ctx.model};
	std::expected<Inverse, Error> inverse = [&] {
		const RecordInto recording = RecordInto::nested(transaction);
		const project::LaneWriteScope scope{project::LaneWrite::Edit};
		const InTransaction in{ctx, &transaction};
		return edit.apply(ctx);
	}();
	if (!inverse) {
		(void)transaction.take(); // the edit failed with nothing changed
		return inverse.error();
	}
	contract::check(*inverse == nullptr, "TkIv a pass's write with an inverse of its own"_f);
	// With no step after all (no room for one), the write stands with no undo, as a take's start failing to record
	// did: it never joins another step, which would undo it with that step's gesture
	const std::expected<commands::StepId, Error> step =
	    model::history().commit(std::move(transaction), &model::pass_run(pass), commands::NoStep::BreakHistory);
	if (!step) {
		return step.error();
	}
	if (*step != commands::kNoStep) {
		model::label_step(*step, ActionType::RECORD);
	}
	return Error::NONE;
}

} // namespace deluge::edits
