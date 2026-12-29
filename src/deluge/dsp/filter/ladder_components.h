/*
 * Copyright © 2015-2023 Synthstrom Audible Limited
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

#include "util/fixedpoint.h"
#include "util/lookuptables/lookuptables.h"
#include <cstdint>

// What the filters' sample at a time loops are made of

namespace deluge::dsp::filter {

/// Has the compiler finish both of these before it starts on anything that uses either. It takes a multiply's result to
/// be there straight away, so left alone it puts off a tanh that the next sample is waiting for
[[gnu::always_inline]] inline void finishBoth(q31_t& a, q31_t& b) {
#if defined(__arm__)
	asm("" : "+r"(a), "+r"(b));
#endif
}

/// A stage: returns its output
[[gnu::always_inline]] inline q31_t runStage(q31_t& state, q31_t input, q31_t moveability) {
	const q31_t t = multiply_32x32_rshift32_rounded(input - state, moveability);
	const q31_t output = state + (t << 1);
	state = output + (t << 1);
	return output;
}

/// The tanh getTanHUnknown() has, before its last shift, of input << kShift. That saturates
template <uint32_t kShift>
[[gnu::always_inline]] inline q31_t tanhShifted(q31_t input) {
	const int32_t at = signed_saturate<32 - kShift>(input);
	const int16_t* entry = &tanHSmall[128] + (at >> (24 - kShift));
	const uint32_t between =
	    kShift > 8 ? static_cast<uint32_t>(at) << (kShift - 8) : static_cast<uint32_t>(at) >> (8 - kShift);
	const int32_t value = entry[0];
	return (value << 16) + (entry[1] - value) * static_cast<int32_t>(between & 0xFFFF);
}

/// getTanHAntialiased(input << kShift, last, 1), on a quarter of the multiplies: the table's tanh averaged over the way
/// from the last value to this one. That saturates
template <uint32_t kShift>
[[gnu::always_inline]] inline q31_t tanhAntialiased(q31_t input, uint32_t& last) {
	constexpr size_t kRow = (1 << 7) + 1;
	const uint32_t at = (static_cast<uint32_t>(signed_saturate<31 - kShift>(input)) << (kShift + 1)) + 2147483648u;
	const int16_t* row = &tanH2d[last >> 26][at >> 25];
	const auto between = static_cast<int32_t>((at >> 10) & 0x7FFF);
	const int32_t first = (row[0] << 15) + (row[1] - row[0]) * between;
	const int32_t second = (row[kRow] << 15) + (row[kRow + 1] - row[kRow]) * between;
	const auto betweenRows = static_cast<int32_t>((last << 5) & 0x7FFFFFFF);
	last = at;
	return (first + (multiply_32x32_rshift32(second - first, betweenRows) << 1)) >> 2;
}

/// To fixed point, with `one` as 1. The value has to fit: nothing here saturates
[[gnu::always_inline]] inline q31_t toFixed(float value, float one) {
	return static_cast<q31_t>(value * one);
}

class BasicFilterComponent {
public:
	BasicFilterComponent() { reset(); }
	// moveability is tan(f)/(1+tan(f))
	[[gnu::always_inline]] inline q31_t doFilter(q31_t input, q31_t moveability) {
		// b = memory + 2t, memory' = b + 2t = memory + 4t. Written so both adds can use a shifted operand and don't
		// depend on each other. Identical result (two's complement wraparound).
		q31_t t = multiply_32x32_rshift32_rounded(input - memory, moveability);
		q31_t b = (q31_t)((uint32_t)memory + ((uint32_t)t << 1));
		memory = (q31_t)((uint32_t)memory + ((uint32_t)t << 2));
		return b;
	}
	[[gnu::always_inline]] inline int32_t doAPF(q31_t input, int32_t moveability) {
		q31_t a = multiply_32x32_rshift32_rounded(input - memory, moveability) << 1;
		q31_t b = a + memory;
		memory = a + b;
		return b * 2 - input;
	}
	[[gnu::always_inline]] inline void affectFilter(q31_t input, int32_t moveability) {
		memory += multiply_32x32_rshift32_rounded(input - memory, moveability) << 2;
	}
	[[gnu::always_inline]] inline void reset() { memory = 0; }
	[[gnu::always_inline]] inline q31_t getFeedbackOutput(int32_t feedbackAmount) {
		return multiply_32x32_rshift32_rounded(memory, feedbackAmount) << 2;
	}
	[[gnu::always_inline]] inline q31_t getFeedbackOutputWithoutLshift(int32_t feedbackAmount) {
		return multiply_32x32_rshift32_rounded(memory, feedbackAmount);
	}

	q31_t memory = 0;
};
} // namespace deluge::dsp::filter
