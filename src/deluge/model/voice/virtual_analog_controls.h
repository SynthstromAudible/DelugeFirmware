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
#include <cstring>

/// What a virtual analog warper does (the Mod 1 and Mod 2 menus' type). Saved as warpTypeToString()
enum class AnalogWarpType : uint8_t {
	OFF,
	FM,   ///< Phase modulates its target, while its level is up
	SYNC, ///< Restarts its target's phase every cycle
};
inline constexpr int32_t kNumAnalogWarpTypes = 3;

constexpr char const* warpTypeToString(AnalogWarpType type) {
	switch (type) {
	case AnalogWarpType::OFF:
		return "off";
	case AnalogWarpType::FM:
		return "fm";
	case AnalogWarpType::SYNC:
		return "sync";
	}
	return "fm";
}

inline AnalogWarpType stringToWarpType(char const* string) {
	if (!strcmp(string, "off")) {
		return AnalogWarpType::OFF;
	}
	if (!strcmp(string, "sync")) {
		return AnalogWarpType::SYNC;
	}
	return AnalogWarpType::FM;
}

/// What the virtual analog engine reads from a voice's params for a block (see voice_virtual_analog.cpp). A voice keeps
/// the last block's, so each block ramps from them. Not initialised: it's filled in whole every block, and a voice's
/// copy at its first block.
struct VirtualAnalogControls {
	/// A unit's three params, about ±1
	struct Unit {
		float timbre;
		float colour;
		float shape;
	};
	std::array<Unit, kNumSources> oscillators;
	/// Each oscillator's output fed back into its phase, in cycles per unit of output
	std::array<float, kNumSources> oscillatorFeedback;
	std::array<Unit, kNumModulators> warpers;
};
