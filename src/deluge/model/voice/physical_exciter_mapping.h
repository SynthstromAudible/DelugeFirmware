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
#include <array>
#include <cstdint>

/// @file
/// @brief Which exciter the physical engine plays for each osc type.
///
/// In SynthMode::PHYSICAL the osc type menu chooses a source's exciter. Each exciter is stored as one of the osc types.
namespace deluge::model::voice {

/// The physical engine's exciters. voice_physical.cpp static_asserts that they match the engine's exciter order.
enum class PhysicalExciterKind : uint8_t { PLUCK, STRIKE, NOISE };

/// One osc type and the exciter it plays as
struct PhysicalExciterMapping {
	OscType oscillator;
	PhysicalExciterKind exciter;
};

/// Every osc type the physical engine maps to an exciter. The first three are the types its menu stores, in the
/// exciters' order. ANALOG_SQUARE plays as noise too: a sound switched in from another mode can hold it, and it's a
/// square.
inline constexpr std::array kPhysicalExciterMappings{
    PhysicalExciterMapping{OscType::SAW, PhysicalExciterKind::PLUCK},
    PhysicalExciterMapping{OscType::SINE, PhysicalExciterKind::STRIKE},
    PhysicalExciterMapping{OscType::SQUARE, PhysicalExciterKind::NOISE},
    PhysicalExciterMapping{OscType::ANALOG_SQUARE, PhysicalExciterKind::NOISE},
};

/// The osc types the physical mode's menu offers, one per exciter, in the exciters' order. Menu option i stores the
/// type at i, and that type plays as exciter i.
inline constexpr std::array<OscType, 3> kPhysicalOscillatorTypes{
    kPhysicalExciterMappings[0].oscillator,
    kPhysicalExciterMappings[1].oscillator,
    kPhysicalExciterMappings[2].oscillator,
};

/// The exciter @p oscillator plays as. Any type not in kPhysicalExciterMappings, which a sound switched in from another
/// mode can hold, plays as a pluck.
constexpr PhysicalExciterKind physicalExciterFor(OscType oscillator) {
	for (const PhysicalExciterMapping& mapping : kPhysicalExciterMappings) {
		if (mapping.oscillator == oscillator) {
			return mapping.exciter;
		}
	}
	return PhysicalExciterKind::PLUCK;
}

} // namespace deluge::model::voice