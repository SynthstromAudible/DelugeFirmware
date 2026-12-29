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
#include <algorithm>
#include <cstdint>

// What the filters' sample at a time loops are made of

namespace deluge::dsp::filter {

/// For a loop whose instructions stay in the order written. GCC takes the multiplies in util/fixedpoint.h to be done
/// straight away, as they're inline assembly, and puts them in an order that waits for most of them. So a sample's work
/// and the next one's have to be written interleaved, with each multiply's result used about two multiplies later. The
/// function can't be inlined, as it would then go by its caller's settings
#if defined(__GNUC__) && !defined(__clang__)
#define FILTER_NO_REORDER gnu::optimize("no-schedule-insns", "no-schedule-insns2", "no-tree-ter")
/// The same for NEON, where copying a sum to another register has to wait for it: this leaves out most of the copies
#define FILTER_NO_REORDER_NEON                                                                                         \
	gnu::optimize("no-schedule-insns", "no-schedule-insns2", "no-tree-ter", "rename-registers")
#else
#define FILTER_NO_REORDER
#define FILTER_NO_REORDER_NEON
#endif

/// A stage: returns its output
[[gnu::always_inline]] inline q31_t runStage(q31_t& state, q31_t input, q31_t moveability) {
	const q31_t t = multiply_32x32_rshift32_rounded(input - state, moveability);
	const q31_t output = state + (t << 1);
	state = output + (t << 1);
	return output;
}

/// A stage's output at half the scale of its input, in two instructions rather than four. Its state is at half scale
/// too, and moves on with halvingStageNext()
[[gnu::always_inline]] inline q31_t halvingStage(q31_t state, q31_t input, q31_t moveability) {
	return multiply_accumulate_32x32_rshift32_rounded(state, input - (state << 1), moveability);
}
[[gnu::always_inline]] inline q31_t halvingStageNext(q31_t state, q31_t output) {
	return (output << 1) - state;
}

/// tanHLines from its middle, for TanhFromLines. A loop has to hold on to it, or GCC puts the middle back in each
/// time
[[gnu::always_inline]] inline const int32_t* tanhLines() {
	const int32_t* middle = &tanHLines[256];
#if defined(__arm__)
	asm("" : "+r"(middle));
#endif
	return middle;
}

/// getTanHUnknown()'s tanh, of input / 2^(23 - kShift) and with 1 as 2^31, in three instructions: which line, the line,
/// and along it. With a kShift it's four. An input past the end saturates. It comes out as if the
/// input were 1 higher, as the line's rise is also at the bottom of its value
template <int32_t kShift = 0>
struct TanhFromLines {
	q31_t input;
	int32_t line;
	TanhFromLines() = default;
	/// The first two instructions
	[[gnu::always_inline]] TanhFromLines(const int32_t* lines, q31_t input_)
	    : input(input_), line(lines[signed_saturate<9>(input_ >> (15 - kShift))]) {}
	/// The rest
	[[gnu::always_inline]] operator q31_t() const {
		const auto along = kShift < 0
		                       ? input >> -kShift
		                       : static_cast<int32_t>(static_cast<uint32_t>(input) << std::max<int32_t>(kShift, 0));
#if defined(__arm__)
		return __smlabb(along, line, line);
#else
		return line + static_cast<int16_t>(along) * static_cast<int16_t>(line);
#endif
	}
};

/// TanhFromLines averaged over the way from the last input to this one, for less aliasing: of the tanh at about a fifth
/// and four fifths of the way, which is as good as a cubic through it
struct AntialiasedTanhFromLines {
	TanhFromLines<> early;
	TanhFromLines<> late;
	/// @param last The last input, which has to have been saturated to 24 bits. Moved on to this one
	[[gnu::always_inline]] AntialiasedTanhFromLines(const int32_t* lines, q31_t input, q31_t& last) {
		input = signed_saturate<24>(input);
		const q31_t way = input - last;
		const q31_t fifth = (way >> 2) - (way >> 5);
		early = {lines, last + fifth};
		late = {lines, input - fifth};
		last = input;
	}
	/// Half the tanh, so with 1 as 2^30
	[[gnu::always_inline]] q31_t half() const { return (early >> 2) + (late >> 2); }
};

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
