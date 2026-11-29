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

// The warp alias gate's ceilings: each mode's 2x-path alias share (dB, energy outside f0's harmonics over all), as
// measured on 2026-11-28 (host and ARM agree to 0.01 dB) plus 3 dB, rounded up to 0.1 dB. f0 is about 2 kHz and the
// depth 0.7, a stress case: PM, both syncs, fold and drive stay loud at 2x, the evidence for the 4x / BLEP follow-on.
// RING and AM, clean at the measurement floor before, re-measured 2026-11-29 with the mipmapped bands (−91.65 and
// −95.16 dB: the 512-sample bands' interpolation floor). Re-measure with WARP_ALIAS_PRINT=1 and update together with
// the reason.

#include <array>

namespace records {
/// In the order of warp_alias_spec's kModes: FM_LINEAR, FM_PHASE, SYNC_HARD, SYNC_RATIO, RING, AM, PW_SQUEEZE,
/// PW_ASYM, PW_HARMONIC, FOLD, DRIVE (a saw at depth 0.7), then FM_PHASE with feedback (a sine at depth 0.2).
inline constexpr std::array<double, 12> kWarpAliasCeilingDb{-51.9, -2.0,  -15.0, -12.7, -88.6, -92.1,
                                                            -28.4, -37.4, -27.8, -7.6,  -26.6, -27.4};
} // namespace records
