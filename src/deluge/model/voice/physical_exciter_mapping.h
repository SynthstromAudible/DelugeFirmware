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

#include "definitions_cxx.hpp"
#include "dsp/fixed/osc/physical/state.h"
#include <array>
#include <cstddef>

/// @file
/// @brief Which exciter the physical engine plays for each osc type.
///
/// In SynthMode::PHYSICAL the osc type menu chooses a source's exciter. Each exciter is stored as one of the osc types.
/// The exciters are the engine's own enum, from its state.h, which has no NEON in it.
namespace deluge::model::voice {

using deluge::dsp::fixed::physical::Exciter;

/// One osc type and the exciter it plays as
struct PhysicalExciterMapping {
	OscType oscillator;
	Exciter exciter;
};

/// Every osc type the physical engine maps to an exciter. The first five are the types its menu stores, in the
/// exciters' order. ANALOG_SQUARE plays as noise too: a sound switched in from another mode can hold it, and it's a
/// square.
inline constexpr std::array kPhysicalExciterMappings{
    PhysicalExciterMapping{OscType::SAW, Exciter::PLUCK},
    PhysicalExciterMapping{OscType::SINE, Exciter::STRIKE},
    PhysicalExciterMapping{OscType::SQUARE, Exciter::NOISE},
    PhysicalExciterMapping{OscType::TRIANGLE, Exciter::PITCHED_NOISE},
    PhysicalExciterMapping{OscType::ANALOG_SAW_2, Exciter::PULSED},
    PhysicalExciterMapping{OscType::ANALOG_SQUARE, Exciter::NOISE},
};

/// The osc types the physical mode's menu offers, one per exciter, in the exciters' order. Menu option i stores the
/// type at i, and that type plays as exciter i.
inline constexpr std::array<OscType, 5> kPhysicalOscillatorTypes{
    kPhysicalExciterMappings[0].oscillator, kPhysicalExciterMappings[1].oscillator,
    kPhysicalExciterMappings[2].oscillator, kPhysicalExciterMappings[3].oscillator,
    kPhysicalExciterMappings[4].oscillator,
};

// The menu shows an exciter's value as its option number (osc/type.h's physicalIndex()). So the first five mappings
// must be pluck, strike, noise, pitched and pulsed, the exciters' values 0 to 4.
static_assert(static_cast<size_t>(kPhysicalExciterMappings[0].exciter) == 0
              && static_cast<size_t>(kPhysicalExciterMappings[1].exciter) == 1
              && static_cast<size_t>(kPhysicalExciterMappings[2].exciter) == 2
              && static_cast<size_t>(kPhysicalExciterMappings[3].exciter) == 3
              && static_cast<size_t>(kPhysicalExciterMappings[4].exciter) == 4);

/// The exciter @p oscillator plays as. Any type not in kPhysicalExciterMappings, which a sound switched in from another
/// mode can hold, plays as a pluck.
constexpr Exciter physicalExciterFor(OscType oscillator) {
	for (const PhysicalExciterMapping& mapping : kPhysicalExciterMappings) {
		if (mapping.oscillator == oscillator) {
			return mapping.exciter;
		}
	}
	return Exciter::PLUCK;
}

} // namespace deluge::model::voice
