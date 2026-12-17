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
#include "sine.h"
#include "dsp/core/fixed_point_neon.h"
#include <array>
#include <cstdint>
#include <limits>

namespace {
/// A full-circle phase is a q32 value: 2^32 represents one cycle.
constexpr int kPhaseBits = 32;
/// The table (detail::kSineEntries) holds 2^8 == 256 interpolation entries (one per 1/256 of a cycle).
constexpr int kTableSizeMagnitude = 8;

/// The top kTableSizeMagnitude bits of the phase select the table entry; the next
/// kInterpWeightBits bits are the interpolation weight.
constexpr int kIndexShift = kPhaseBits - kTableSizeMagnitude; // 24
/// The interpolation weight is a Q15 fraction — INT16_MAX (0x7FFF) masks it to 15 bits,
/// so we shift the phase down to leave those 15 bits at the bottom.
constexpr int kInterpWeightBits = 15;
constexpr int kFractionShift = kIndexShift - kInterpWeightBits; // 9

} // namespace

namespace deluge::dsp::fixed {

[[gnu::hot]] Argon<int32_t> sine(Argon<uint32_t> phase) {
	// Q15 interpolation weight: the kInterpWeightBits phase bits just below the index.
	// ShiftRightNarrow drops to a 16-bit lane; the mask clears the index bit that leaks
	// into the top of that lane, leaving a 15-bit fraction.
	ArgonHalf<int16_t> fraction =
	    phase.ShiftRightNarrow<kFractionShift>().BitwiseAnd(std::numeric_limits<int16_t>::max()).As<int16_t>();

	// The table entry index is the top kTableSizeMagnitude bits of the phase. The gather
	// scales the offset by its stride (2 int16 per entry) internally since argon 90fde9a
	// "Fix load bugs", so pass the entry index directly — do NOT pre-multiply by 2.
	Argon<uint32_t> index = phase >> kIndexShift;

	auto [value, diff] = ArgonHalf<int16_t>::LoadGatherOffsetIndexInterleaved<2>(
	    reinterpret_cast<const int16_t*>(detail::kSineEntries.data()), index.Narrow());

	// Linear interpolation, value + diff × fraction: the Q15 value widened to Q31, plus the doubled, saturating
	// product of the Q15 difference and the Q15 weight, also Q31.
	const auto entry = Q16Half<15>::from_raw(value);
	return mla_doubling_wide_sat(from_q16(entry), Q16Half<15>::from_raw(diff), Q16Half<15>::from_raw(fraction)).raw();
}

} // namespace deluge::dsp::fixed
