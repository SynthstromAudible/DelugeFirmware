/*
 * Copyright © 2018-2023 Synthstrom Audible Limited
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

#include "model/consequence/consequence_clip_instance_existence.h"
#include "definitions_cxx.hpp"
#include "libdeluge/system.h"
#include "model/clip/clip_instance.h"
#include "model/instrument/instrument.h"
#include "model/project_bridge/topology_bridge.h"
#include "util/misc.h"

ConsequenceClipInstanceExistence::ConsequenceClipInstanceExistence(Output* newOutput, ClipInstance* clipInstance,
                                                                   ExistenceChangeType newType) {
	output = newOutput;
	clip = clipInstance->clip;
	pos = clipInstance->pos;
	length = clipInstance->length;
	id = clipInstance->id;

	type = newType;
}

Error ConsequenceClipInstanceExistence::revert(TimeType time, ModelStack* modelStack) {

	if (time == util::to_underlying(type)) { // (Re-)delete
		int32_t i = output->clipInstances.firstAtOrAfter(pos);
		if (i < 0 || i >= std::ssize(output->clipInstances)) {
			return Error::BUG;
		}
		output->clipInstances.erase(output->clipInstances.begin() + i);
	}

	else { // (Re-)create
		int32_t i = output->clipInstances.insertSorted(pos).value_or(-1);
		ClipInstance* clipInstance = output->clipInstances.tryGet(i);
		if (!clipInstance) {
			return Error::INSUFFICIENT_RAM;
		}
		AudioExcludedSection section; // the render walks the arrangement's instances: it sees this one whole
		clipInstance->length = length;
		clipInstance->clip = clip;
		clipInstance->id = id;
		deluge::bridge::mark_topology_dirty();
	}

	return Error::NONE;
}
