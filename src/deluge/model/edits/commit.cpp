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

#include "model/edits/commit.h"

#include "base/error.h"
#include "model/action/action_logger.h"
#include "model/action/history.h"
#include "model/action/step_label.h"
#include "model/edits/edit.h"
#include "model/edits/recording.h"
#include "model/edits/reversible_edit.h"
#include "model/song/song.h"
#include "modulation/automation/record_events.h"
#include "modulation/params/lane_publication.h"
#include "project/lane_write_scope.h"

import std.compat;
import deluge.base.contract;
import deluge.commands.history;
import deluge.project.change_feed;
import deluge.project.transaction;

using namespace deluge::site::literals;

namespace deluge::edits {

namespace {

/// @brief Commits @p transaction's pairs through the history's API and labels the step they went in, when it is this
///        commit's: one it opened, or its run's. A step the pairs only folded into (no room for one of their own) keeps
///        the label its own commit gave it.
/// @return The commit's error, or Error::NONE.
Error commit(project::Transaction&& transaction, model::StepLabel label, commands::Run* run, commands::NoStep no_step) {
	commands::History& history = model::history();
	const commands::StepId newest = history.next_undo().value_or(commands::kNoStep);
	const std::optional<commands::StepId> own = run != nullptr ? history.run_step(*run) : std::nullopt;
	const std::expected<commands::StepId, Error> step = history.commit(std::move(transaction), run, no_step);
	if (!step) {
		return step.error();
	}
	if (*step != commands::kNoStep && (*step != newest || own == *step)) {
		model::label_step(*step, label.type);
	}
	return Error::NONE;
}

/// @brief What every outermost apply does first: a take's values committed (which can open a step of its own), then
///        the table writes the render queued, no gesture's, landed before the edit's transaction.
void settle_before(::Song& song) {
	modulation::commitRecording(song);
	(void)land_render_mapping_writes(song);
}

} // namespace

Error apply(Context& ctx, Edit& edit, model::StepLabel label, commands::Run* run, commands::NoStep no_step) {
	if (recording_open()) {
		return apply(ctx, edit); // inside another edit's transaction: part of that one, which holds what it replaces
	}
	modulation::LaneOperation operation; // its lanes published for the render once it is whole
	settle_before(ctx.song);
	const bool may_open = actionLogger.may_open_step(label.type, label.from_menu);
	if (!may_open && no_step == commands::NoStep::Refuse) {
		return Error::UNSPECIFIED; // refused before anything changed, keeping what there is to redo
	}
	// The step holds every record the edit replaced, the param managers' too, as a step a StepOpening opens does
	project::Transaction transaction{ctx.model};
	const Error error = [&] {
		const RecordInto recording{transaction};
		const project::LaneWriteScope scope{project::LaneWrite::Edit};
		const InTransaction in{ctx, &transaction};
		return edit.apply(ctx);
	}();
	Error committed = Error::NONE;
	if (may_open) {
		committed = commit(std::move(transaction), label, run, no_step);
	}
	else {
		fold_into_newest(ctx.song, transaction.take()); // no step may open: the newest holds what it replaced
	}
	if (error != Error::NONE) {
		return error;
	}
	if (committed != Error::NONE) {
		return committed;
	}
	edit.emitEvent(ctx);
	return Error::NONE;
}

Error apply_unheld(Context& ctx, Edit& edit) {
	if (recording_open()) {
		return apply(ctx, edit); // inside another edit's transaction: part of that one
	}
	modulation::LaneOperation operation;
	settle_before(ctx.song);
	project::Transaction transaction{ctx.model};
	const Error error = [&] {
		const RecordInto recording{transaction};
		const project::LaneWriteScope scope{project::LaneWrite::Runtime};
		const InTransaction in{ctx, &transaction};
		return edit.apply(ctx);
	}();
	// No step holds them; the engine's followers see the write as any made with no step to take it
	ctx.song.live.feed.deliver(project::Change{transaction.take(), project::Cause::Write});
	if (error == Error::NONE) {
		edit.emitEvent(ctx);
	}
	return error;
}

Error apply(Context& ctx, ReversibleEdit& edit, model::StepLabel label, commands::Run* run, commands::NoStep no_step) {
	contract::check(edit.versioned(), "CmVs a commit of an edit whose undo is not its versions"_f);
	if (!edit.versioned()) {
		return Error::BUG;
	}
	if (recording_open()) {
		// Inside another edit's transaction: its writes note into that one, whose step holds them
		const project::LaneWriteScope scope{project::LaneWrite::Edit};
		std::expected<Inverse, Error> inverse = edit.apply(ctx);
		if (!inverse) {
			return inverse.error();
		}
		contract::check(*inverse == nullptr, "CmIv a versioned edit with an inverse of its own"_f);
		if (*inverse) {
			actionLogger.note_record_failed();
		}
		return Error::NONE;
	}
	modulation::LaneOperation operation;
	settle_before(ctx.song);
	if (!actionLogger.may_open_step(label.type, label.from_menu)) {
		if (no_step == commands::NoStep::Refuse) {
			return Error::UNSPECIFIED;
		}
		// No step may open: the edit applies unrecorded, letting go of what no step holds
		const Error error = apply(ctx, edit, static_cast<Action*>(nullptr));
		if (error == Error::NONE && no_step == commands::NoStep::BreakHistory) {
			actionLogger.note_record_failed(); // done with no undo: older steps must not replay onto it
		}
		return error;
	}
	project::Transaction transaction{ctx.model};
	std::expected<Inverse, Error> inverse = [&] {
		const RecordInto recording{transaction};
		const project::LaneWriteScope scope{project::LaneWrite::Edit};
		const InTransaction in{ctx, &transaction};
		return edit.apply(ctx);
	}();
	if (!inverse) {
		(void)transaction.take(); // the edit failed with nothing changed
		return inverse.error();
	}
	contract::check(*inverse == nullptr, "CmIv a versioned edit with an inverse of its own"_f);
	if (*inverse) {
		actionLogger.note_record_failed(); // its undo is not its pairs alone: the history cannot walk back past it
	}
	return commit(std::move(transaction), label, run, no_step);
}

} // namespace deluge::edits
