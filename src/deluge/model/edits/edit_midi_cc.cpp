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

#include "model/edits/edit_midi_cc.h"

#include "definitions_cxx.hpp"
#include "memory/heaps.h" // alloc_sdram
#include "model/action/action.h"
#include "model/action/action_logger.h"
#include "model/consequence/consequence_cc_delta.h"
#include "model/edits/midi_cc_model.h"
#include "modulation/action/action_type.h"
#include "playback/recording_pass.h"
#include "project/param_address.h"

#include <new>
#include <utility>

namespace deluge::edits {

void recordCcEdit(const project::ParamAddress& owner, CcEdit edit) {
	// The edit that caused it is the open Action, whatever its type; with none open, a parameter change's.
	Action* action = actionLogger.firstAction[BEFORE];
	if (action == nullptr || !action->openForAdditions) {
		const ActionType type = actionLogger.getParameterChangeActionType();
		action = type == ActionType::RECORD ? actionLogger.step_for(type, playback::current_pass())
		                                    : actionLogger.getNewAction(type, ActionAddition::ALLOWED);
	}
	if (action == nullptr) {
		return;
	}
	if (void* memory = deluge::memory::alloc_sdram(sizeof(ConsequenceCcDelta)); memory != nullptr) {
		action->addConsequence(new (memory) ConsequenceCcDelta(owner, std::move(edit)));
	}
	else {
		actionLogger.note_record_failed();
	}
}

} // namespace deluge::edits
