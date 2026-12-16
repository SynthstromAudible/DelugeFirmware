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

#include "modulation/midi/midi_param_vector.h"
#include "modulation/midi/midi_param.h"
#include "modulation/params/param_collection.h"
#include "project/param_layers.h"
#include <cstdint>
#include <iterator>

MIDIParam* MIDIParamVector::getParamFromCC(int32_t cc) {
	auto it = find_key(cc);
	return (it != end()) ? &*it : nullptr;
}

MIDIParam* MIDIParamVector::getOrCreateParamFromCC(int32_t cc, int32_t defaultValue, bool allowCreation) {
	int32_t i = firstAtOrAfter(cc);
	if (i < std::ssize(*this) && (*this)[i].cc == cc) {
		return &(*this)[i];
	}
	if (!allowCreation) {
		return nullptr;
	}
	MIDIParam* param = insertParam(i);
	if (param != nullptr) {
		param->cc = cc;
		// Write the store (the CC's inline nodes_), so a learned-then-saved CC persists this value. A CC made here is
		// in no owner's store yet: binding it to one makes its value an offset from the owner's baseline.
		param->param.setBase(param->nodes_, deluge::project::kUnownedBaseline, defaultValue);
		ParamCollection::noteSetChanged(); // a lane to play, made: its clip's player re-keys at the next block start
	}
	return param;
}

MIDIParam* MIDIParamVector::insertParam(int32_t i) {
	if (!insertAt(i)) {
		return nullptr;
	}
	return &(*this)[i];
}
