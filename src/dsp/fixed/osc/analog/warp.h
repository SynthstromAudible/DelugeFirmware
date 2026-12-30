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

#include <argon.hpp>
#include <cstdint>

/// @file
/// @brief What a warp is: what a warper does to the oscillator it's paired with.
///
/// A part is two pairs, each an oscillator and a warper of its own (part.h). A warper is never heard itself, only
/// through what it does to its oscillator, and each kind of warp does that its own way (warps/):
///  - FM renders the warper's sine as a block of phase offsets, which its oscillator's pass adds to where it reads
///    (StoredOffsets);
///  - phase distortion works out how far its oscillator's phase is moved at each sample, offsets read as FM's are;
///  - ring renders it as a block of multipliers for its oscillator's output (Multiplied);
///  - sync renders nothing: the warper is a master whose ramp says where its oscillator's phase restarts (SyncedPhase).
///
/// So an oscillator is always one pass of the driver's (driver.h), read through the phase source its warp gives it,
/// and the cores never see a warp. A new warp is its phase source (or one of these reused), what makes it from the
/// warper's params and state, and its case in part.cpp's render_pair().
///
/// A warper's pitch is its ratio (WarperSetup::ratio), a ratio of its oscillator's. Its three params (BlockParams) mean
/// what its warp says, as an oscillator's core's do.
namespace deluge::dsp::fixed::analog {

/// @p increment times @p ratio (a warper's ratio: a pitch as a ratio of its oscillator's). Kept below Nyquist an
/// octave at a time, so it stays in tune with what it follows.
///
/// In NEON, with no float compares: each would wait on the VFP's flags (vmrs), which holds the A9 up, and this is
/// worked out every block for every warper. Halving the product until it's below 2^31 is exact, so it's the same as
/// capping its exponent at 2^30's, done on its bits
[[gnu::always_inline]] inline uint32_t ratio_increment(uint32_t increment, float ratio) {
	const Argon<float> ratioed =
	    Argon<uint32_t>{increment}.ConvertTo<float>() * Argon<float>{ratio}.Max(Argon<float>{0.f});
	const Argon<uint32_t> bits = ratioed.As<uint32_t>();
	constexpr uint32_t kHalfNyquist = 127 + 30; // 2^30's biased exponent
	const Argon<uint32_t> octaves = bits.ShiftRight<23>().SubtractSaturate(Argon<uint32_t>{kHalfNyquist});
	Argon<uint32_t> kept = // (not const: GetLane() needs it so)
	    (bits - octaves.ShiftLeft<23>()).As<float>().ConvertTo<uint32_t>();
	return kept.GetLane<0>();
}

} // namespace deluge::dsp::fixed::analog
