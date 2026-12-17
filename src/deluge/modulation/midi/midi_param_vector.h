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

#pragma once

#include "modulation/midi/midi_param.h"
#include "util/container/ordered_pos_vector.h"

#include <cstddef>
#include <cstdint>

/// @brief The most CC lanes one collection holds: every MIDI CC number and the expression keys above them.
inline constexpr std::size_t kMaxNumMIDIParams = 128;

class MIDIParamVector : public deluge::OrderedPosVector<MIDIParam, &MIDIParam::cc> {
public:
	MIDIParam* getParamFromCC(int32_t cc);
	MIDIParam* insertParam(int32_t i);
	MIDIParam* getOrCreateParamFromCC(int32_t cc, int32_t defaultValue = 0, bool allowCreation = true);
};
