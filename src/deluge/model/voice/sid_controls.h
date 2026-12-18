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

#include "dsp/fixed/osc/sid/waves.h"
#include <array>
#include <cstdint>
#include <cstring>

/// @file
/// @brief SynthMode::SID's per-oscillator settings (Sound::sidWaves, sidRing, sidChips), and how they're saved.

using SidWave = deluge::dsp::fixed::sid::Wave;
using SidChip = deluge::dsp::fixed::sid::Chip;

inline constexpr int32_t kNumSidWaves = 8;
inline constexpr int32_t kNumSidChips = 2;

/// Each wave's name in a save, in its enum's order (the osc type menu's too)
inline constexpr std::array<char const*, kNumSidWaves> kSidWaveNames{
    "triangle", "saw", "pulse", "noise", "sawTriangle", "pulseTriangle", "pulseSaw", "pulseSawTriangle",
};
static_assert(static_cast<int32_t>(SidWave::PULSE_SAW_TRIANGLE) == kNumSidWaves - 1);

constexpr char const* sidWaveToString(SidWave wave) {
	const auto index = static_cast<size_t>(wave);
	return index < kSidWaveNames.size() ? kSidWaveNames[index] : kSidWaveNames[1];
}

/// A saved wave's name back to it: the saw for anything else
inline SidWave stringToSidWave(char const* string) {
	for (size_t i = 0; i < kSidWaveNames.size(); i++) {
		if (!strcmp(string, kSidWaveNames[i])) {
			return static_cast<SidWave>(i);
		}
	}
	return SidWave::SAW;
}

constexpr char const* sidChipToString(SidChip chip) {
	return chip == SidChip::MOS8580 ? "8580" : "6581";
}

/// A saved chip's name back to it: the 6581 for anything else
inline SidChip stringToSidChip(char const* string) {
	return !strcmp(string, "8580") ? SidChip::MOS8580 : SidChip::MOS6581;
}
