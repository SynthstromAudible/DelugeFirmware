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

#include "model/consequence/consequence_cc_delta.h"

#include "definitions_cxx.hpp"
#include "model/edits/midi_cc_model.h"
#include "model/model_stack.h"
#include "model/song/song.h"
#include "project/param_address.h"

import std;

ConsequenceCcDelta::ConsequenceCcDelta(deluge::project::ParamAddress owner, CcEdit edit)
    : owner_(owner), edit_(std::move(edit)) {
}

Error ConsequenceCcDelta::revert(TimeType time, ModelStack* modelStack) {
	deluge::edits::midi_ccs::apply(*modelStack->song, owner_, edit_, time);
	listed_ = !listed_;
	return Error::NONE;
}
