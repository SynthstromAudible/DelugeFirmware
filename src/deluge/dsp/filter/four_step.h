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

#include "dsp/filter/ladder_components.h"
#include "util/fixedpoint.h"
#include <argon.hpp>
#include <array>
#include <cstddef>
#include <utility>

namespace deluge::dsp::filter {

/// A linear filter run four samples at a time.
///
/// Each sample out of a filter depends on the state the one before it left, so run directly it can only go one sample
/// at a time, waiting for every multiply. But as long as nothing in it saturates, four samples out and the state after
/// them are just weighted sums of the four samples in and the state before them. This works those weights out from what
/// the filter does in one sample, and then applies them with NEON.
///
/// @tparam kStates How many states the filter has. With fewer than 4 the rest have to be 0 everywhere
template <size_t kStates>
class FourStep {
	template <size_t>
	friend class FourStep;
	template <size_t, typename>
	friend class FourStepSaturated;
	static_assert(kStates >= 1 && kStates <= 4);

public:
	using Vec = Argon<float>;

	/// What the filter does in one sample
	struct OneStep {
		std::array<Vec, 4> stateFromState; ///< [i]: what each state gets from state i
		Vec stateFromInput;
		Vec outFromState;
		float outFromInput;
	};

	[[gnu::always_inline]] explicit FourStep(const OneStep& one) {
		const std::array<Vec, 4>& a = one.stateFromState;
		const std::array<Vec, 4> a2 = multiply(a, a);
		stateS_ = multiply(a2, a2);

		// What a sample in leaves in the state, one to four samples later
		stateX_[3] = one.stateFromInput;
		stateX_[2] = apply(a, stateX_[3]);
		stateX_[1] = apply(a2, stateX_[3]);
		stateX_[0] = apply(a2, stateX_[2]);

		// The output from the state, one sample per vector and then one state per vector
		const std::array<Vec, 4> aRows = transpose(a);
		const std::array<Vec, 4> a2Rows = transpose(a2);
		std::array<Vec, 4> out;
		out[0] = one.outFromState;
		out[1] = apply(aRows, out[0]);
		out[2] = apply(a2Rows, out[0]);
		out[3] = apply(a2Rows, out[1]);
		outS_ = transpose(out);

		// The output from a sample in: straight away, and then through the state it left
		const Vec none{0.f};
		const Vec later = apply(outS_, one.stateFromInput);
		outX_[0] = Vec{one.outFromInput}.template Extract<3>(later);
		outX_[1] = none.template Extract<3>(outX_[0]);
		outX_[2] = none.template Extract<2>(outX_[0]);
		outX_[3] = none.template Extract<1>(outX_[0]);
	}

	/// Filters a mono buffer in place.
	/// @param numSamples A multiple of 4, and not 0
	[[gnu::always_inline]] void renderMono(q31_t* sample, size_t numSamples, std::array<q31_t, 4>& state) const {
		const Weights weights{outX_, outS_, stateX_, stateS_};
		const q31_t* const last = sample + (numSamples - 4);
		Channel channel{weights, state, Argon<int32_t>::Load(sample)};
		for (; sample != last; sample += 4) {
			channel.advance(weights, Argon<int32_t>::Load(sample + 4)).StoreTo(sample);
		}
		channel.advance(weights, Argon<int32_t>{0}).StoreTo(sample);
		channel.finish(state);
	}

	/// Filters an interleaved stereo buffer in place.
	///
	/// The loop's instructions stay in the order written. A multiply-accumulate takes 2 cycles, but the next one to the
	/// same sum waits about 8 for it, so left and right and their outputs and states are taken in turn. The weights,
	/// which don't all fit in registers, are read in order and well before they're used
	/// @param numFrames A multiple of 4, and not 0
	[[gnu::noinline, FILTER_NO_REORDER]] void
	renderStereo(q31_t* sample, size_t numFrames, std::array<q31_t, 4>& stateL, std::array<q31_t, 4>& stateR) const {
		// The input's weights, then the state's, each for the next state and then for the output
		constexpr size_t kInputs = 4;
		constexpr size_t kWeights = (kInputs + kStates) * 2;
		alignas(16) std::array<float, kWeights * 4> weights;
#pragma GCC unroll 4
		for (size_t i = 0; i < kInputs; i++) {
			stateX_[i].StoreTo(&weights[i * 8]);
			outX_[i].StoreTo(&weights[i * 8 + 4]);
		}
#pragma GCC unroll 4
		for (size_t i = 0; i < kStates; i++) {
			stateS_[i].StoreTo(&weights[(kInputs + i) * 8]);
			outS_[i].StoreTo(&weights[(kInputs + i) * 8 + 4]);
		}

		struct Side {
			Vec s;    ///< The state before these four samples
			Vec x;    ///< The samples
			Vec out;  ///< What they come out as
			Vec next; ///< The state after them
		};
		auto [firstL, firstR] = Argon<int32_t>::LoadInterleaved<2>(sample);
		Side left{Argon<int32_t>::Load(stateL.data()).template ConvertTo<float>(), firstL.template ConvertTo<float>()};
		Side right{Argon<int32_t>::Load(stateR.data()).template ConvertTo<float>(), firstR.template ConvertTo<float>()};

		auto add = [&]<size_t kWeight>(Side& side, Vec weight) __attribute__((always_inline)) {
			constexpr size_t kLane = kWeight / 2 % 4;
			Vec& sum = kWeight % 2 == 0 ? side.next : side.out;
			if constexpr (kWeight < 2) {
				sum = weight.Multiply(side.x.template GetLane<kLane>());
			}
			else if constexpr (kWeight < kInputs * 2) {
				sum = sum.MultiplyAdd(weight, side.x.template GetLane<kLane>());
			}
			else {
				sum = sum.MultiplyAdd(weight, side.s.template GetLane<kLane>());
			}
		};
		auto fourFrames = [&]<bool kLast>() __attribute__((always_inline)) {
			const float* from = weights.data();
#if defined(__arm__)
			asm(""
			    : "+r"(
			        from)); // Or GCC reads them all before the loop, and then again from the stack where they're used
#endif
			Vec weight = Vec::Load(from);
			Vec following = Vec::Load(from + 4);
			[&]<size_t... kWeight>(std::index_sequence<kWeight...>) __attribute__((always_inline)) {
				(
				    [&]() __attribute__((always_inline)) {
					    Vec afterThat = following;
					    if constexpr (kWeight + 2 < kWeights) {
						    afterThat = Vec::Load(from + (kWeight + 2) * 4);
					    }
					    add.template operator()<kWeight>(left, weight);
					    add.template operator()<kWeight>(right, weight);
					    if constexpr (!kLast && kWeight == kInputs * 2 + 1) {
						    // The samples have been used, so the next ones can come in
						    auto [l, r] = Argon<int32_t>::LoadInterleaved<2>(sample + 8);
						    left.x = l.template ConvertTo<float>();
						    right.x = r.template ConvertTo<float>();
					    }
					    weight = following;
					    following = afterThat;
				    }(),
				    ...);
			}(std::make_index_sequence<kWeights>{});
			left.s = left.next;
			right.s = right.next;
			const Argon<int32_t> l = left.out.template ConvertTo<int32_t>();
			argon::store_interleaved(sample, l, right.out.template ConvertTo<int32_t>());
			sample += 8;
		};
		for (const q31_t* const last = sample + (numFrames - 4) * 2; sample != last;) {
			fourFrames.template operator()<false>();
		}
		fourFrames.template operator()<true>();
		left.s.template ConvertTo<int32_t>().StoreTo(stateL.data());
		right.s.template ConvertTo<int32_t>().StoreTo(stateR.data());
	}

private:
	struct Weights {
		std::array<Vec, 4> outX;
		std::array<Vec, 4> outS;
		std::array<Vec, 4> stateX;
		std::array<Vec, 4> stateS;
	};

	/// What the input adds to the output and the next state is worked out four samples ahead, while the state's share
	/// is waited for: then the only wait from one state to the next is for its own four multiplies
	struct Channel {
		Vec s;
		Vec outShare;
		Vec stateShare;

		[[gnu::always_inline]] Channel(const Weights& w, const std::array<q31_t, 4>& state, Argon<int32_t> first)
		    : s{Argon<int32_t>::Load(state.data()).template ConvertTo<float>()},
		      outShare{applyAll(w.outX, first.template ConvertTo<float>())},
		      stateShare{applyAll(w.stateX, first.template ConvertTo<float>())} {}

		/// @param following The four samples after these
		[[gnu::always_inline]] Argon<int32_t> advance(const Weights& w, Argon<int32_t> following) {
			Vec x = following.template ConvertTo<float>();
			Vec out = outShare.MultiplyAdd(w.outS[0], s.template GetLane<0>());
			Vec next = stateShare.MultiplyAdd(w.stateS[0], s.template GetLane<0>());
			outShare = w.outX[0].Multiply(x.template GetLane<0>());
			stateShare = w.stateX[0].Multiply(x.template GetLane<0>());
			if constexpr (kStates > 1) {
				out = out.MultiplyAdd(w.outS[1], s.template GetLane<1>());
				next = next.MultiplyAdd(w.stateS[1], s.template GetLane<1>());
			}
			outShare = outShare.MultiplyAdd(w.outX[1], x.template GetLane<1>());
			stateShare = stateShare.MultiplyAdd(w.stateX[1], x.template GetLane<1>());
			if constexpr (kStates > 2) {
				out = out.MultiplyAdd(w.outS[2], s.template GetLane<2>());
				next = next.MultiplyAdd(w.stateS[2], s.template GetLane<2>());
			}
			outShare = outShare.MultiplyAdd(w.outX[2], x.template GetLane<2>());
			stateShare = stateShare.MultiplyAdd(w.stateX[2], x.template GetLane<2>());
			if constexpr (kStates > 3) {
				out = out.MultiplyAdd(w.outS[3], s.template GetLane<3>());
				next = next.MultiplyAdd(w.stateS[3], s.template GetLane<3>());
			}
			outShare = outShare.MultiplyAdd(w.outX[3], x.template GetLane<3>());
			stateShare = stateShare.MultiplyAdd(w.stateX[3], x.template GetLane<3>());
			s = next;
			return out.template ConvertTo<int32_t>();
		}
		[[gnu::always_inline]] void finish(std::array<q31_t, 4>& state) const {
			s.template ConvertTo<int32_t>().StoreTo(state.data());
		}
	};

	[[gnu::always_inline]] static Vec applyAll(const std::array<Vec, 4>& columns, Vec weights) {
		return FourStep<4>::apply(columns, weights);
	}
	/// The weighted sum of the columns. (Takes copies, as picking a lane needs a vector that isn't const)
	[[gnu::always_inline]] static Vec apply(const std::array<Vec, 4>& columns, Vec weights) {
		Vec sum = columns[0].Multiply(weights.template GetLane<0>());
		if constexpr (kStates > 1) {
			sum = sum.MultiplyAdd(columns[1], weights.template GetLane<1>());
		}
		if constexpr (kStates > 2) {
			sum = sum.MultiplyAdd(columns[2], weights.template GetLane<2>());
		}
		if constexpr (kStates > 3) {
			sum = sum.MultiplyAdd(columns[3], weights.template GetLane<3>());
		}
		return sum;
	}
	[[gnu::always_inline]] static std::array<Vec, 4> multiply(const std::array<Vec, 4>& a, std::array<Vec, 4> b) {
		std::array<Vec, 4> product{Vec{0.f}, Vec{0.f}, Vec{0.f}, Vec{0.f}};
#pragma GCC unroll 4
		for (size_t i = 0; i < kStates; i++) {
			product[i] = apply(a, b[i]);
		}
		return product;
	}
	[[gnu::always_inline]] static std::array<Vec, 4> transpose(const std::array<Vec, 4>& m) {
		const std::array<Vec, 2> even = m[0].ZipWith(m[2]);
		const std::array<Vec, 2> odd = m[1].ZipWith(m[3]);
		const std::array<Vec, 2> low = even[0].ZipWith(odd[0]);
		const std::array<Vec, 2> high = even[1].ZipWith(odd[1]);
		return {low[0], low[1], high[0], high[1]};
	}

	// [i]: what the four samples out, or the state after them, get from sample in i (X) or state i (S)
	std::array<Vec, 4> outX_;
	std::array<Vec, 4> outS_;
	std::array<Vec, 4> stateX_;
	std::array<Vec, 4> stateS_;
};

} // namespace deluge::dsp::filter
