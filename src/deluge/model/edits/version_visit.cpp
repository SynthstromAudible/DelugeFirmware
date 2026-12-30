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

#include "model/edits/version_visit.h"
#include "board_config.h" // PLACE_SDRAM_TEXT: the history's visits, interaction tier only

#include "base/error.h"
#include "definitions_cxx.hpp"
#include "model/action/action.h"
#include "model/action/action_logger.h"
#include "model/consequence/consequence.h"
#include "model/consequence/consequence_edit.h"
#include "model/edits/edit.h"
#include "model/edits/record_pairs.h"
#include "model/edits/recording.h"
#include "model/edits/reversible_edit.h"
#include "model/song/song.h"
#include "modulation/automation/record_events.h"
#include "modulation/params/lane_publication.h"
#include "project/lane_write_scope.h"

import deluge.project.transaction;

namespace deluge::edits {

VersionVisit::~VersionVisit() {
	if (is_open()) {
		(void)cancel();
	}
	else if (dropped_) {
		actionLogger.forget_visit(*this);
	}
}

bool VersionVisit::open(::Song& song) {
	if (is_open()) {
		return true;
	}
	held_ = actionLogger.make_held_step(type_);
	if (held_ == nullptr) {
		return false;
	}
	song_ = &song;
	dropped_ = false;
	actionLogger.note_visit(*this);
	return true;
}

Error VersionVisit::write(Context& ctx, Edit& edit) {
	if (!is_open()) {
		return Error::UNSPECIFIED;
	}
	// As a gesture's step takes an edit: every record it replaces noted, the param stores' included
	deluge::modulation::LaneOperation operation;
	deluge::modulation::commitRecording(ctx.song);
	project::CapturedVersions captured;
	Error error = Error::NONE;
	{
		project::Transaction transaction{ctx.model};
		{
			const RecordInto recording = RecordInto::nested(transaction);
			const project::LaneWriteScope scope{project::LaneWrite::Edit};
			const InTransaction in{ctx, &transaction};
			error = edit.apply(ctx);
		}
		captured = transaction.take();
	}
	if (!captured.empty()) {
		record_pairs(*held_, ctx.song, std::move(captured));
	}
	if (error == Error::NONE) {
		edit.emitEvent(ctx);
	}
	return error;
}

Error VersionVisit::apply(Context& ctx, ReversibleEdit& edit) {
	if (!is_open()) {
		return Error::UNSPECIFIED;
	}
	return edits::apply(ctx, edit, held_);
}

Error VersionVisit::noting(::Song& song, const std::function<Error()>& fn) {
	if (!is_open()) {
		return Error::UNSPECIFIED;
	}
	project::Transaction transaction{song.project};
	const Error error = [&] {
		const RecordInto recording = RecordInto::nested(transaction);
		return fn();
	}();
	project::CapturedVersions captured = transaction.take();
	if (!captured.empty()) {
		record_pairs(*held_, song, std::move(captured));
	}
	return error;
}

bool VersionVisit::adopt_newest() {
	if (!is_open() || !actionLogger.preview_open()) {
		return false;
	}
	const Action* const newest = actionLogger.firstAction[BEFORE];
	const RunKey run{.key = MergeKey::Preview, .scope = actionLogger.preview_serial()};
	if (newest == nullptr || !holds_run(*newest, run)) {
		return false;
	}
	Action* const taken = actionLogger.detach_newest_step();
	actionLogger.close_preview(); // nothing landed since the anchor now: the set-aside redo history comes back
	// The preview's step is the older: the held step's records go in front of its own, and it holds the view as the
	// preview found it
	Consequence* const own = std::exchange(held_->firstConsequence, nullptr);
	if (own != nullptr) {
		Consequence* tail = own;
		while (tail->next != nullptr) {
			tail = tail->next;
		}
		tail->next = taken->firstConsequence;
		taken->firstConsequence = own;
	}
	taken->take_facts_of(*held_);
	taken->type = type_;
	actionLogger.free_held_step(held_);
	held_ = taken;
	return true;
}

PLACE_SDRAM_TEXT void VersionVisit::record(project::CapturedVersions pairs) {
	if (is_open() && !pairs.empty()) {
		record_pairs(*held_, *song_, std::move(pairs));
	}
}

uint32_t VersionVisit::commit() {
	if (!is_open()) {
		return 0;
	}
	actionLogger.forget_visit(*this);
	Action* const step = std::exchange(held_, nullptr);
	uint32_t linked = 0;
	if (step->empty()) {
		actionLogger.free_held_step(step);
	}
	else {
		// The steps made while it was held changed what they changed since its edits: it undoes only its own
		Context ctx{*song_, song_->project};
		for (Consequence* c = step->firstConsequence; c != nullptr; c = c->next) {
			if (c->type == Consequence::CONSEQUENCE_EDIT) {
				auto* const record = static_cast<ConsequenceEdit*>(c);
				if (record->merge_key() == MergeKey::RECORD_PAIRS && record->inverse() != nullptr) {
					static_cast<RecordPairs*>(record->inverse())->rebase(ctx);
				}
			}
		}
		actionLogger.link_step(step);
		linked = step->id;
	}
	settle_kept_drums(*song_);
	return linked;
}

VisitCancel VersionVisit::cancel() {
	if (!is_open()) {
		const bool was_dropped = std::exchange(dropped_, false);
		if (was_dropped) {
			actionLogger.forget_visit(*this);
		}
		return VisitCancel::Dropped;
	}
	actionLogger.forget_visit(*this);
	Action* const step = std::exchange(held_, nullptr);
	const bool kept = actionLogger.put_back_held(*step);
	actionLogger.free_held_step(step);
	settle_kept_drums(*song_);
	return kept ? VisitCancel::Partly : VisitCancel::PutBack;
}

void VersionVisit::drop() noexcept {
	if (held_ != nullptr) {
		actionLogger.free_held_step(std::exchange(held_, nullptr));
	}
	dropped_ = true;
}

Error apply(Context& ctx, ReversibleEdit& edit, const Landing& where) {
	if (const StepOpening* opening = std::get_if<StepOpening>(&where); opening != nullptr) {
		return apply(ctx, edit, *opening);
	}
	VersionVisit* visit = std::get<VersionVisit*>(where);
	return visit != nullptr ? visit->apply(ctx, edit) : Error::UNSPECIFIED;
}

} // namespace deluge::edits
