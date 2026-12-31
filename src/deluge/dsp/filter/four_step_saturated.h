/*
 * Copyright © 2026 Mark Adams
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

#include "dsp/filter/four_step.h"
#include "dsp/filter/ladder_components.h"
#include "util/fixedpoint.h"
#include <argon.hpp>
#include <array>
#include <cstddef>
#include <utility>

namespace deluge::dsp::filter {

/// A stereo filter that's linear but for a saturation in its feedback loop, run four steps at a time.
///
/// The saturation has to go one step at a time, as what goes into it depends on what last came out of it. But all the
/// rest is linear, so as in FourStep, what goes into the next four saturations is a weighted sum of the state before
/// them, bar what those four feed each other (feeds_). And the samples out and the next state are weighted sums of that
/// state and of what the four saturations came to (x). So NEON does the sums, and the CPU's own registers, which it can
/// look things up in a table from, the saturations. Things only cross between the two once per four steps.
///
/// In mono it's no faster than going one sample at a time with a look at the next one's feedback, as in lpladder.cpp:
/// half of NEON's time would go on waiting for the saturations.
///
/// @tparam Saturation What makes the way into the filter of what's fed back. It has:
///  - kInputInSum: whether the samples in just get added to what's fed back, times input()
///  - kOversample: whether each sample in is taken twice, and only every second one out is kept
///  - operator()(left, right, the two samples in), which takes the two sides from what's fed back to x. It should do
///    them in turn, as each has a lot of waits
template <size_t kStates, typename Saturation>
class FourStepSaturated {
	using Linear = FourStep<kStates>;
	using Vec = Linear::Vec;
	using Half = ArgonHalf<float>;

public:
	using OneStep = Linear::OneStep;
	/// The fewest steps it saves time for, given what the weights cost
	static constexpr size_t kWorthwhile = 32;

	/// @param one What the filter does in one step, with x as its input
	/// @param fedBack What's fed back to the saturation from each state, at the scale it takes it
	[[gnu::always_inline]] FourStepSaturated(const OneStep& one, Vec fedBack, const Saturation& saturation)
	    : saturation_(saturation) {
		const Linear linear{one};
		// What's fed back to each of the four saturations, one per vector and then one state per vector
		const std::array<Vec, 4> steps = Linear::transpose(one.stateFromState);
		std::array<Vec, 4> back;
		back[0] = fedBack;
		back[1] = Linear::apply(steps, back[0]);
		back[2] = Linear::apply(steps, back[1]);
		back[3] = Linear::apply(steps, back[2]);
		back = Linear::transpose(back);
#pragma GCC unroll 4
		for (size_t i = 0; i < kStates; i++) {
			weights_[2 * i] = back[i];
			weights_[2 * i + 1] = linear.outS_[i];
			weights_[2 * kStates + i] = linear.stateS_[i];
		}
#pragma GCC unroll 4
		for (size_t i = 0; i < 4; i++) {
			weights_[3 * kStates + 2 * i] = linear.stateX_[i];
			weights_[3 * kStates + 2 * i + 1] = linear.outX_[i];
		}
		// These multiply 32 bits by 32 and keep the top 32
		(Linear::apply(back, one.stateFromInput) * 0x1p32f).template ConvertTo<int32_t>().StoreTo(feeds_.data());
	}

	/// Filters an interleaved stereo buffer in place. The loop's instructions stay in the order written
	/// @param numFrames A multiple of 4, and not 0
	[[gnu::noinline, FILTER_NO_REORDER_NEON]] void render(q31_t* sample, size_t numFrames, std::array<q31_t, 4>& stateL,
	                                                      std::array<q31_t, 4>& stateR) const;

private:
	static constexpr size_t kWeights = 3 * kStates + 8;
	/// In the order they're used: from each state to the saturations and to the samples out, from each state to the
	/// next state, and then from each x to the next state and to the samples out
	std::array<Vec, kWeights> weights_;
	/// [i]: what a saturation's output adds to what's fed back to the one i + 1 after it
	std::array<int32_t, 4> feeds_;
	Saturation saturation_;
};

template <size_t kStates, typename Saturation>
[[gnu::noinline, FILTER_NO_REORDER_NEON]] void
FourStepSaturated<kStates, Saturation>::render(q31_t* sample, size_t numFrames, std::array<q31_t, 4>& stateL,
                                               std::array<q31_t, 4>& stateR) const {
	constexpr auto accumulate = multiply_accumulate_32x32_rshift32_rounded;
	constexpr size_t kPerBlock = Saturation::kOversample ? 4 : 8;
	const Saturation saturate = saturation_;
	const auto [feed1, feed2, feed3, unused] = feeds_;
	const q31_t* const last = sample + numFrames * 2 - kPerBlock;

	// Everything's in twos, left and right, and in variables of its own, so that it stays in registers
	Vec sL = Argon<int32_t>::Load(stateL.data()).template ConvertTo<float>(); // The state
	Vec sR = Argon<int32_t>::Load(stateR.data()).template ConvertTo<float>();
	Vec backL, backR; // What's fed back
	Vec outL, outR;
	Vec nextL, nextR; // The next state

	// The weights are loaded three before they're used
	const float* weights;
	Vec weight, weightAfter, weightThen;
	auto load = [&](Vec& to) __attribute__((always_inline)) {
#if defined(__arm__)
		asm("" : "+r"(weights)); // Or GCC loads them where they're used
#endif
		to = Vec::Load(weights);
		weights += 4;
	};
	auto rewind = [&]() __attribute__((always_inline)) { weights = reinterpret_cast<const float*>(weights_.data()); };
	/// Weights number kWeight times a lane of each side, added to a sum for each side
	auto add = [&]<size_t kWeight, size_t kLane, bool kFirst = false>(Vec& toL, Vec& toR, Vec byL, Vec byR)
	               __attribute__((always_inline)) {
		               if constexpr (kFirst) {
			               toL = weight.Multiply(byL.template GetLane<kLane>());
			               toR = weight.Multiply(byR.template GetLane<kLane>());
		               }
		               else {
			               toL = toL.MultiplyAdd(weight, byL.template GetLane<kLane>());
			               toR = toR.MultiplyAdd(weight, byR.template GetLane<kLane>());
		               }
		               weight = weightAfter;
		               weightAfter = weightThen;
		               if constexpr (kWeight + 3 == kWeights) {
			               rewind();
		               }
		               load(weightThen);
	               };
	auto fromState = [&]<size_t i>() __attribute__((always_inline)) {
		add.template operator()<2 * i, i, i == 0 && !Saturation::kInputInSum>(backL, backR, sL, sR);
		add.template operator()<2 * i + 1, i, i == 0>(outL, outR, sL, sR);
	};
	auto toState = [&]<size_t i>() __attribute__((always_inline)) {
		if constexpr (i < kStates) {
			add.template operator()<2 * kStates + i, i, i == 0>(nextL, nextR, sL, sR);
		}
	};
	auto fromX = [&]<size_t i>(Half xL, Half xR) __attribute__((always_inline)) {
#if defined(__arm__)
		if constexpr (i == 1) {
			// It'll be the state, whose lanes are only to be had in the lower half of the registers. Said here it's
			// moved there now, and not after its last sum, which would be a wait
			asm("" : "+t"(nextL));
			asm("" : "+t"(nextR));
		}
#endif
		add.template operator()<3 * kStates + 2 * i, i % 2>(nextL, nextR, Vec{xL, xL}, Vec{xR, xR});
		add.template operator()<3 * kStates + 2 * i + 1, i % 2>(outL, outR, Vec{xL, xL}, Vec{xR, xR});
	};

	// The samples in, if they're just added to what's fed back
	Argon<int32_t> inL, inR;
	auto loadInput = [&](const q31_t* from) __attribute__((always_inline)) {
		if constexpr (Saturation::kInputInSum) {
			auto [l, r] = Argon<int32_t>::LoadInterleaved<2>(from);
			inL = l;
			inR = r;
		}
	};
	auto convertInput = [&]() __attribute__((always_inline)) {
		if constexpr (Saturation::kInputInSum) {
			backL = inL.template ConvertTo<float>();
			backR = inR.template ConvertTo<float>();
		}
	};
	auto scaleInput = [&]() __attribute__((always_inline)) {
		if constexpr (Saturation::kInputInSum) {
			backL = backL.Multiply(saturate.input);
			backR = backR.Multiply(saturate.input);
		}
	};

	// Crossing over takes a while, so both sides are on their way at once
	auto toNeon = [](q31_t firstL, q31_t secondL, q31_t firstR, q31_t secondR, Half& xL, Half& xR)
	                  __attribute__((always_inline)) {
		                  ArgonHalf<int32_t> l{firstL};
		                  ArgonHalf<int32_t> r{firstR};
		                  l = l.template GetLane<1>().Set(secondL);
		                  r = r.template GetLane<1>().Set(secondR);
		                  xL = l.template ConvertTo<float>();
		                  xR = r.template ConvertTo<float>();
	                  };

	rewind();
	load(weight);
	load(weightAfter);
	load(weightThen);
	loadInput(sample);
	convertInput();
	scaleInput();
	while (true) {
		const bool more = sample != last;
		fromState.template operator()<0>();
		fromState.template operator()<1>();
		fromState.template operator()<2>();
		if constexpr (kStates == 4) {
			fromState.template operator()<3>();
		}

		Argon<int32_t> wholeL = backL.template ConvertTo<int32_t>();
		Argon<int32_t> wholeR = backR.template ConvertTo<int32_t>();
		q31_t back0L = wholeL.template GetLane<0>();
		q31_t back1L = wholeL.template GetLane<1>();
		q31_t back0R = wholeR.template GetLane<0>();
		q31_t back1R = wholeR.template GetLane<1>();
		q31_t back2L = wholeL.template GetLane<2>();
		q31_t back3L = wholeL.template GetLane<3>();
		q31_t back2R = wholeR.template GetLane<2>();
		q31_t back3R = wholeR.template GetLane<3>();

		// From here on the saturations, each waiting for the last, go with whatever NEON can do without them
		const q31_t* const second = sample + (Saturation::kOversample ? 0 : 2);
		const q31_t* const third = sample + (Saturation::kOversample ? 2 : 4);
		const q31_t* const fourth = sample + (Saturation::kOversample ? 2 : 6);
		loadInput(more ? sample + kPerBlock : sample);
		q31_t x0L = back0L;
		q31_t x0R = back0R;
		saturate(x0L, x0R, sample);
		toState.template operator()<0>();
		convertInput();
		back1L = accumulate(back1L, x0L, feed1);
		back2L = accumulate(back2L, x0L, feed2);
		back1R = accumulate(back1R, x0R, feed1);
		back2R = accumulate(back2R, x0R, feed2);
		toState.template operator()<1>();
		scaleInput();
		back3L = accumulate(back3L, x0L, feed3);
		back3R = accumulate(back3R, x0R, feed3);
		q31_t x1L = back1L;
		q31_t x1R = back1R;
		saturate(x1L, x1R, second);
		back2L = accumulate(back2L, x1L, feed1);
		back3L = accumulate(back3L, x1L, feed2);
		back2R = accumulate(back2R, x1R, feed1);
		back3R = accumulate(back3R, x1R, feed2);
		toState.template operator()<2>();
		Half x01L, x01R;
		toNeon(x0L, x1L, x0R, x1R, x01L, x01R);
		q31_t x2L = back2L;
		q31_t x2R = back2R;
		saturate(x2L, x2R, third);
		back3L = accumulate(back3L, x2L, feed1);
		back3R = accumulate(back3R, x2R, feed1);
		toState.template operator()<3>();
		fromX.template operator()<0>(x01L, x01R);
		q31_t x3L = back3L;
		q31_t x3R = back3R;
		saturate(x3L, x3R, fourth);
		Half x23L, x23R;
		toNeon(x2L, x3L, x2R, x3R, x23L, x23R);

		fromX.template operator()<1>(x01L, x01R);
		fromX.template operator()<2>(x23L, x23R);
		fromX.template operator()<3>(x23L, x23R);
		sL = nextL;
		sR = nextR;
		const Argon<int32_t> l = outL.template ConvertTo<int32_t>();
		const Argon<int32_t> r = outR.template ConvertTo<int32_t>();
		if constexpr (Saturation::kOversample) {
			Argon<int32_t>{l.TransposeWith(r)[1]}.StoreTo(sample);
		}
		else {
			argon::store_interleaved(sample, l, r);
		}
		if (!more) {
			break;
		}
		sample += kPerBlock;
	}
	sL.template ConvertTo<int32_t>().StoreTo(stateL.data());
	sR.template ConvertTo<int32_t>().StoreTo(stateR.data());
}

} // namespace deluge::dsp::filter
