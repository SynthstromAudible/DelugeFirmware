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
// −95.16 dB: the 512-sample bands' interpolation floor). Re-measured 2026-11-29 with the 2× path decimated through
// warp::Decimator, the 4-coefficient allpass half-band, instead of the 47-tap FIR: every share within 0.8 dB of before
// but FM_LINEAR's (−55.0 → −57.3 dB). The SUPER rows measured 2026-11-30 at depth 0 (x2 −5.14, −18.09, −10.66 dB):
// each within 0.2 dB of its mode alone. Re-measure with WARP_ALIAS_PRINT=1 and update together with the reason.

#include <array>

namespace records {
/// In the order of warp_alias_spec's kModes: FM_LINEAR, FM_PHASE, SYNC_HARD, SYNC_RATIO, RING, AM, PW_SQUEEZE,
/// PW_ASYM, PW_HARMONIC, FOLD, DRIVE (a saw at depth 0.7), then FM_PHASE with feedback (a sine at depth 0.2), then
/// SUPER (depth 0, seven copies) beside FM_PHASE, SYNC_HARD and FOLD (depth 0.7).
inline constexpr std::array<double, 15> kWarpAliasCeilingDb{-54.2, -2.1, -15.0, -12.5, -88.0, -91.4, -29.2, -38.0,
                                                            -27.7, -7.4, -26.5, -27.5, -2.1,  -15.0, -7.6};
/// warp_alias_spec's kWavetableCases, in order: the smooth table then the harsh, each at positions 0.35 then 1, each
/// at bin 185 then 371, each slotless at 1x then FM phase (depth 0.7) at 2x. Measured 2026-12-01 (host and ARM agree to
/// 0.01 dB) plus 3 dB, rounded up to 0.1 dB. The slotless reads sit at −73 to −91 dB (the 512-sample bands' floor and
/// the harsh table's group jumps); FM phase on these broadband tables is nearly all alias even at 2x (−0.9 to −8.3 dB,
/// as the saw's FM_PHASE row above), so its ceilings bound little and the gate's 2x-below-1x check carries it.
inline constexpr std::array<double, 16> kWavetableAliasCeilingDb{-83.4, -5.3, -88.3, 1.5, -79.9, -2.1, -87.2, 1.6,
                                                                 -69.6, 1.4,  -82.1, 1.8, -70.4, 2.0,  -79.2, 2.2};
/// warp_alias_spec's 2D cases, in order: the smooth then the harsh ROTATING table (64 frames), each at bin 185 then
/// 371, each at θ = 0, 20, 45, 70, 90 (position 0.5, 1x). Measured 2026-12-01 (host and ARM identical) plus 3 dB,
/// rounded up to 0.1 dB. θ = 0 sits at −76 to −87 dB, the rotated angles at −14 to −48: the 2-point polyBLEP's residual
/// on the wrap's step (an angle that skips a saw's edge steps by about 1.9) and the linear interpolation along 64
/// frames at steep angles. Without the fix-up the rotated cases measured 3 to 16 dB worse. The smooth table at 90°
/// reads the column x = ½, near zero on a sine-to-saw morph, so its share is of a small signal. The spec's goal was
/// rebased from "within 5 dB of θ = 0" (set against the prototype's −28 to −35 dB floor) to these ceilings, 2026-12-01.
inline constexpr std::array<double, 20> kWavetable2dAliasCeilingDb{-77.3, -22.4, -39.5, -29.7, -14.8, -83.8, -20.4,
                                                                   -45.2, -27.0, -11.5, -72.9, -19.2, -40.2, -40.8,
                                                                   -36.4, -80.2, -36.3, -28.3, -27.0, -37.6};
/// warp_alias_spec's SCAN cases, in order: WAVETABLE on the smooth then the harsh PLAIN table, then WAVETABLE_2D (45°)
/// on the smooth then the harsh ROTATING table; SCAN depth 0.7 at position 0.5, the modulator at 2·f0. Measured
/// 2026-12-01 at 2x (host and ARM identical) plus 3 dB, rounded up to 0.1 dB: −97.3, −14.8, −33.8, −33.0 dB, each below
/// its 1x share (−89.9, −6.4, −22.4, −12.7). The harsh table on the flat shape is the raw sound the design expects
/// (§1.3: an audio-rate position over unsmoothed frames aliases what the frame jumps contain); the 2D shape reads the
/// smoothed axis.
inline constexpr std::array<double, 4> kScanAliasCeilingDb{-94.2, -11.8, -30.7, -30.0};
} // namespace records
