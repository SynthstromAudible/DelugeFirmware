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
#pragma once

#include "dsp/fixed/osc/analog/state.h"
#include "dsp/fixed/osc/sid/oscillator.h"
#include "dsp/fixed/osc/supersaw.h"

namespace deluge::dsp {

/// A virtual analog source's units: source s keeps oscillator s and warper s
struct AnalogUnits {
	fixed::analog::UnitState oscillator;
	fixed::analog::UnitState warper;
};

/// The state an oscillator keeps beyond its main phase
union OscAuxData {
	fixed::Supersaw::SidePhases supersawPhases; /// the side saws' phases
	AnalogUnits analog;                         /// in SynthMode::VIRTUAL_ANALOG, whatever the osc type
	fixed::sid::OscillatorState sid;            /// in SynthMode::SID, whatever the osc type
};
} // namespace deluge::dsp
