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

#include <cstdint>

/// @file
/// @brief The analog drum kernels' records: FNV-1a digests (analog_drum_spec_helpers.h) of each kernel's output words
/// over the fixed inputs its spec names. Integer kernels, so one record serves host and ARM.
namespace deluge::dsp::test::analog_drum::records {

/// Strike: delay 1 ms, τ from MI's decay 3072, level 0.42, pedestal 0.08, at 48 kHz, triggered at 3, 4800 samples.
inline constexpr uint32_t kStrike = 0x01D46057;

/// ChamberlinSvf<1> BAND: the bass drum's excitation at 44.1 kHz, 52 Hz, r 0.97, punch 0.6, 4800 samples.
inline constexpr uint32_t kChamberlinSvfBand1 = 0xFC433E7D;
/// ChamberlinSvf<2> HIGH: MI's hat squares at 44.1 kHz, 4700 Hz per pass, r 0.5, 4800 samples.
inline constexpr uint32_t kChamberlinSvfHigh2 = 0x9A2B73CB;

/// SquareCluster<6>: MI's hat frequencies at 44.1 kHz, level 0.3, 4800 samples.
inline constexpr uint32_t kSquareCluster6 = 0x771CE5B3;

/// Clip<27> BIPOLAR at 0.75, Multiply<27> of the drive by its reverse, LeakyIntegrator at 900 Hz and 44.1 kHz: each
/// over the stages spec's 4800-sample drive.
inline constexpr uint32_t kClip27 = 0x0223BCC5;
inline constexpr uint32_t kMultiply27 = 0xAC16C8E5;
inline constexpr uint32_t kLeakyIntegrator = 0xFCD5F725;

/// ExpoDecay: 50 ms at 44.1 kHz, triggered at 3, 4800 samples.
inline constexpr uint32_t kExpoDecay = 0xA6502CC5;

} // namespace deluge::dsp::test::analog_drum::records
