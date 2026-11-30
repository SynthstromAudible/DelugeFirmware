/*
 * Copyright © 2016-2023 Synthstrom Audible Limited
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

#include "model/mod_controllable/mod_controllable.h"
#include "model/model_stack.h"
#include "model/timeline_counter.h"
#include "modulation/automation/auto_param.h"

// modelStack->autoParam will be NULL in this rare case!!
int32_t ModControllable::getKnobPosForNonExistentParam(int32_t whichModEncoder, ModelStackWithAutoParam* modelStack) {
	return -64;
}

// No parameter. The collection and ID are cleared too, as callers reuse the stack a previous lookup filled.
ModelStackWithAutoParam* setTheAutoParamToNull(ModelStackWithThreeMainThings* modelStack) {
	return modelStack->addParamCollectionAndId(nullptr, nullptr, 0)->addAutoParam(nullptr);
}

ModelStackWithAutoParam* ModControllable::getParamFromModEncoder(int32_t whichModEncoder,
                                                                 ModelStackWithThreeMainThings* modelStack,
                                                                 bool allowCreation) {
	return setTheAutoParamToNull(modelStack);
}

ModelStackWithAutoParam* ModControllable::getParamFromMIDIKnob(MIDIKnob& knob,
                                                               ModelStackWithThreeMainThings* modelStack) {

	return setTheAutoParamToNull(modelStack);
}

uint8_t* ModControllable::getModKnobMode() {
	return nullptr;
}
