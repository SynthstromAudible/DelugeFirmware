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

namespace deluge::model::voice {

enum class PhysicalExciterKind : uint8_t { PLUCK, STRIKE, NOISE };

struct PhysicalExciterMapping {
	OscType oscillator;
	PhysicalExciterKind exciter;
};

inline constexpr std::array kPhysicalExciterMappings{
    PhysicalExciterMapping{OscType::SAW, PhysicalExciterKind::PLUCK},
    PhysicalExciterMapping{OscType::SINE, PhysicalExciterKind::STRIKE},
    PhysicalExciterMapping{OscType::SQUARE, PhysicalExciterKind::NOISE},
    PhysicalExciterMapping{OscType::ANALOG_SQUARE, PhysicalExciterKind::NOISE},
};

inline constexpr std::array<OscType, 3> kPhysicalOscillatorTypes{
    kPhysicalExciterMappings[0].oscillator,
    kPhysicalExciterMappings[1].oscillator,
    kPhysicalExciterMappings[2].oscillator,
};

constexpr PhysicalExciterKind physicalExciterFor(OscType oscillator) {
	for (const PhysicalExciterMapping& mapping : kPhysicalExciterMappings) {
		if (mapping.oscillator == oscillator) {
			return mapping.exciter;
		}
	}
	return PhysicalExciterKind::PLUCK;
}

} // namespace deluge::model::voice