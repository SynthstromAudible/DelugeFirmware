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

#include <array>
#include <cstdint>

/// @file
/// @brief What the engine keeps between blocks, apart from the driver so a voice can hold it without the DSP headers.
namespace deluge::dsp::fixed::analog {

/// What a unit (an oscillator, or a warper's base shape) keeps between blocks
struct UnitState {
	uint32_t phase = 0;             ///< The running phase before the next sample, without warps or feedback
	uint32_t read_phase = 0;        ///< The phase its last sample was read at, warps and feedback included
	float held = 0.f;               ///< Its last sample, not output yet
	std::array<float, 5> history{}; ///< Its last five samples' values, oldest first, for feedback

	/// Start from @p start_phase, with nothing held or fed back
	static constexpr UnitState starting_at(uint32_t start_phase) {
		return {.phase = start_phase, .read_phase = start_phase};
	}
};

} // namespace deluge::dsp::fixed::analog
