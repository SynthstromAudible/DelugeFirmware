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

#include "definitions_cxx.hpp"
#include "model/action/action.h"
#include "model/action/action_logger.h"
#include "model/edits/reversible_edit.h"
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
	actionLogger.open_preview(serial_);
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

bool PreviewScope::landed() const {
	const Action* const newest = actionLogger.firstAction[BEFORE];
	return newest != nullptr && holds_run(*newest, run());
}

void PreviewScope::commit() {
	if (is_open()) {
		actionLogger.close_preview(0);
	}
}

bool PreviewScope::cancel() {
	if (!is_open()) {
		return true; // a history wipe let it go: nothing holds what it landed
	}
	if (landed()) {
		if (actionLogger.revert(BEFORE, false, false)) {
			actionLogger.deleteLog(AFTER); // the preview's own step, which a cancel leaves nothing to redo
			actionLogger.close_preview(1);
			return true;
		}
		actionLogger.close_preview(0);
		return false; // refused (and noticed): it stands as a step
	}
	const bool landed_nothing = actionLogger.steps_opened_in_preview() == 0;
	actionLogger.close_preview(0);
	return landed_nothing;
}

} // namespace deluge::edits
