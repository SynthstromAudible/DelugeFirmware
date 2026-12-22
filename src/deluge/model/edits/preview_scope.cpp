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

#include "model/edits/preview_scope.h"

#include "base/error.h"
#include "definitions_cxx.hpp"
#include "model/action/action.h"
#include "model/action/action_logger.h"
#include "model/edits/reversible_edit.h"
#include "model/song/song.h"
#include "modulation/action/action_type.h"

import std.compat;

namespace deluge::edits {

PreviewScope::~PreviewScope() {
	commit();
}

void PreviewScope::open(ActionType type) {
	static uint32_t serial = 0;
	if (++serial == 0) {
		++serial; // 0 names no preview
	}
	type_ = type;
	serial_ = serial;
	opened_ = true;
	actionLogger.open_preview(serial_, type_);
}

bool PreviewScope::is_open() const noexcept {
	return serial_ != 0 && actionLogger.preview_serial() == serial_;
}

StepOpening PreviewScope::step() const noexcept {
	return StepOpening{.type = type_,
	                   .addition = ActionAddition::ALLOWED,
	                   .break_history_without_step = true,
	                   .join_same_scope_only = true,
	                   .run = run()};
}

std::optional<StepOpening> PreviewScope::open_step() noexcept {
	if (!actionLogger.preview_open()) {
		return std::nullopt;
	}
	return StepOpening{.type = actionLogger.preview_type(),
	                   .addition = ActionAddition::ALLOWED,
	                   .break_history_without_step = true,
	                   .join_same_scope_only = true,
	                   .run = RunKey{.key = MergeKey::Preview, .scope = actionLogger.preview_serial()}};
}

bool PreviewScope::landed() const {
	const Action* const newest = actionLogger.firstAction[BEFORE];
	return newest != nullptr && holds_run(*newest, run());
}

void PreviewScope::commit() {
	opened_ = false;
	if (is_open()) {
		actionLogger.close_preview();
		settle(); // a wipe that let go of it settled already, or the song it opened over is gone
	}
}

void PreviewScope::settle() {
	if (currentSong != nullptr) {
		settle_kept_drums(*currentSong); // what the preview's drums wait on is decided now
	}
}

bool PreviewScope::undo_own_steps(uint32_t anchor) const {
	std::size_t own = 0;
	for (const Action* step = actionLogger.firstAction[BEFORE]; step != nullptr && step->serial > anchor;
	     step = step->nextAction) {
		if (!holds_run(*step, run())) {
			return false; // another gesture's step came among them
		}
		// Each undo after the newest's is judged before any is made: none is made unless all can be
		if (own++ > 0 && currentSong != nullptr && step->revert_refusal(*currentSong) != Error::NONE) {
			return false;
		}
	}
	for (std::size_t i = 0; i < own; ++i) {
		if (!actionLogger.revert(BEFORE, false, false)) {
			return false; // only the newest can refuse here, which revert() notices: nothing was undone
		}
	}
	actionLogger.deleteLog(AFTER); // the preview's own steps, which a cancel leaves nothing to redo
	return true;
}

PreviewCancel PreviewScope::cancel() {
	if (!std::exchange(opened_, false)) {
		return PreviewCancel::Restored;
	}
	const PreviewCancel left = cancel_steps();
	settle();
	return left;
}

PreviewCancel PreviewScope::cancel_steps() {
	if (actionLogger.preview_serial() == 0) {
		// A history wipe let it go: what it landed since is undone while nothing else came among it
		return undo_own_steps(0) ? PreviewCancel::PutBack : PreviewCancel::Stands;
	}
	if (actionLogger.preview_serial() != serial_) {
		return PreviewCancel::Stands; // another preview opened, which committed this one
	}
	const bool undone = undo_own_steps(actionLogger.preview_anchor());
	actionLogger.close_preview();
	return undone ? PreviewCancel::Restored : PreviewCancel::Stands;
}

} // namespace deluge::edits
