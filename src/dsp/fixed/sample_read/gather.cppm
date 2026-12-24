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

export module deluge.dsp.fixed.sample_read:gather;

import std.compat;
import argon;
import deluge.dsp.fixed.interpolation;
import deluge.dsp.vector;
import :stage;

export namespace deluge::dsp::fixed::sample_read {

/// @file
/// @brief The sample read's interpolation over staging (stage.cppm): each output's taps read straight from memory at
/// its position, four outputs reduced together, instead of a window slid and fed one output at a time.
///
/// A position is the staging slot of an output's newest tap and the phase between it and the next. A step is the
/// sliding window's: the phase on by the increment, the slot down by the phase's whole part. Staging is newest first,
/// so the sixteen slots from a position are the window the slide would hold there, in the windowed-sinc table's order;
/// a step longer than the window passes over frames it never reads, as the slide's jump did. The dot products are
/// wrapping sums of exact Q15 × Q15 products, so their order is free and four outputs reduce at once.

/// @brief A gather's position: the staging slot of the newest tap (play moves to lower slots), and the Q24 phase.
struct GatherPos {
	int32_t newest;
	uint32_t phase;
};

} // namespace deluge::dsp::fixed::sample_read

namespace deluge::dsp::fixed::sample_read::detail {

inline constexpr uint32_t kPhaseFraction = (1u << 24) - 1;

/// @brief The windowed-sinc kernel row for @p phase, blended toward the next row per tap: the interpolator's blend.
[[gnu::always_inline]] inline void sinc_kernel(const int16_t* rows, uint32_t phase, Argon<int16_t>& k0,
                                               Argon<int16_t>& k1) {
	// The phase's top four fraction bits pick the row, the next fifteen blend toward the next row: the interpolator's
	// bit fields of the Q24 word
	const int16_t* row = rows + ((phase >> 20) * kSincKernelTaps);
	const auto blend = static_cast<int16_t>((phase >> 5) & 0x7FFF);
	const auto r0 = Argon<int16_t>::Load(row);
	const auto r1 = Argon<int16_t>::Load(row + 8);
	k0 = r0 + (Argon<int16_t>::Load(row + kSincKernelTaps) - r0).MultiplyFixedQMax(blend);
	k1 = r1 + (Argon<int16_t>::Load(row + kSincKernelTaps + 8) - r1).MultiplyFixedQMax(blend);
}

/// @brief The dot of a blended kernel with the sixteen taps from @p taps, folded to two lanes: wrapping sums of the
/// exact products, whose order is free.
[[gnu::always_inline]] inline ArgonHalf<int32_t> sinc_dot(Argon<int16_t> k0, Argon<int16_t> k1, const int16_t* taps) {
	const auto t0 = Argon<int16_t>::Load(taps);
	const auto t1 = Argon<int16_t>::Load(taps + 8);
	Argon<int32_t> a = k0.GetLow().MultiplyLong(t0.GetLow());
	a = a.MultiplyAddLong(k0.GetHigh(), t0.GetHigh());
	a = a.MultiplyAddLong(k1.GetLow(), t1.GetLow());
	a = a.MultiplyAddLong(k1.GetHigh(), t1.GetHigh());
	return a.GetLow() + a.GetHigh();
}

/// @brief Four outputs' folded lanes reduced to one vector, output i in lane i.
[[gnu::always_inline]] inline QVec<31> reduce4(ArgonHalf<int32_t> a, ArgonHalf<int32_t> b, ArgonHalf<int32_t> c,
                                               ArgonHalf<int32_t> d) {
	// Each output's dot is a Q30 word of the window's Q15 samples, read as the Q31 sample, as interpolate reads it
	return QVec<31>::from_raw(Argon<int32_t>::Combine(a.PairwiseAdd(b), c.PairwiseAdd(d)));
}

} // namespace deluge::dsp::fixed::sample_read::detail

export namespace deluge::dsp::fixed::sample_read {

/// @brief Gathers @p outputs windowed-sinc outputs from @p s, from @p pos, into @p sink four at a time
/// (`sink.put(l, r, count)`, count below 4 only on the last call; @p r repeats @p l for a mono source).
/// @param kernel The kernel variant (`WindowedSincKernel::variant_for`).
/// @param step_first Whether the first output steps first; a read's first output does not (R3 took its step).
/// @return The position after the last output: its newest slot and phase, with no step after it.
template <int Channels, class Sink>
GatherPos sinc_gather(const Staging& s, GatherPos pos, uint32_t inc, int32_t kernel, int32_t outputs, bool step_first,
                      Sink& sink) {
	const int16_t* rows = kWindowedSincKernel.variant(kernel);
	int32_t newest = pos.newest;
	uint32_t phase = pos.phase;
	// The phase is the Q24 word the read head steps (R3, R8): its whole part is the frames a step passes, so the
	// crossings here are that word's arithmetic
	auto step = [&] [[gnu::always_inline]] {
		phase += inc;
		newest -= static_cast<int32_t>(phase >> 24);
		phase &= detail::kPhaseFraction;
	};
	auto one = [&] [[gnu::always_inline]] (ArgonHalf<int32_t>& dl, ArgonHalf<int32_t>& dr) {
		Argon<int16_t> k0;
		Argon<int16_t> k1;
		detail::sinc_kernel(rows, phase, k0, k1);
		dl = detail::sinc_dot(k0, k1, s.l.data() + newest);
		if constexpr (Channels == 2) {
			dr = detail::sinc_dot(k0, k1, s.r.data() + newest);
		}
		else {
			dr = dl;
		}
	};
	if (outputs <= 0) {
		return pos;
	}
	if (step_first) {
		step();
	}
	// Whole groups are straight-line code, so one output's loads and multiplies interleave with the next's; each
	// output, then the step to the next, the step after the last not taken
	int32_t done = 0;
	for (; outputs - done >= 4; done += 4) {
		ArgonHalf<int32_t> l0;
		ArgonHalf<int32_t> l1;
		ArgonHalf<int32_t> l2;
		ArgonHalf<int32_t> l3;
		ArgonHalf<int32_t> r0;
		ArgonHalf<int32_t> r1;
		ArgonHalf<int32_t> r2;
		ArgonHalf<int32_t> r3;
		one(l0, r0);
		step();
		one(l1, r1);
		step();
		one(l2, r2);
		step();
		one(l3, r3);
		sink.put(detail::reduce4(l0, l1, l2, l3), detail::reduce4(r0, r1, r2, r3), 4);
		if (done + 4 == outputs) {
			return {.newest = newest, .phase = phase};
		}
		step();
	}
	// The last one to three outputs
	const int32_t count = outputs - done;
	const ArgonHalf<int32_t> zero{0};
	ArgonHalf<int32_t> l0;
	ArgonHalf<int32_t> r0;
	ArgonHalf<int32_t> l1 = zero;
	ArgonHalf<int32_t> r1 = zero;
	ArgonHalf<int32_t> l2 = zero;
	ArgonHalf<int32_t> r2 = zero;
	one(l0, r0);
	if (count > 1) {
		step();
		one(l1, r1);
	}
	if (count > 2) {
		step();
		one(l2, r2);
	}
	sink.put(detail::reduce4(l0, l1, l2, zero), detail::reduce4(r0, r1, r2, zero), count);
	return {.newest = newest, .phase = phase};
}

} // namespace deluge::dsp::fixed::sample_read
