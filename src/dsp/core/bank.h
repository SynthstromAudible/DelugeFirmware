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

#include "dsp/core/copies.h"
#include "dsp/core/kernel.h"
#include "dsp/core/pack.h"
#include "dsp/core/pack_f32.h"
#include "dsp/core/poly_kernel.h"
#include "dsp/core/sample.h"
#include "dsp/core/stereo_of.h"
#include "dsp/core/types.h"

import std.compat;
#include <cassert>

/// @file
/// @brief Bank<K, N, Mix>: one signal into N copies of a float kernel, each with its own settings, mixed to the
/// output: a filter, comb or allpass bank.
namespace deluge::dsp {

namespace mix {
/// @brief The lanes summed in lane order.
struct Sum {};
/// @brief Each lane times its gain, summed in lane order.
struct Weighted {};
/// @brief The even lanes summed to left, the odd lanes to right, each in lane order.
struct StereoPair {};
} // namespace mix

/// @brief N copies of @p K reading one input: each sample broadcasts to every lane, one step over Pack<f32, N> steps
/// every copy, and @p Mix reduces the lanes to the output.
/// @details Settings per lane and one mode, as @ref Poly; a K that declares `prepare` has it called once per block
/// on the packed coefficients and state, as Poly does. A block of a kernel with runs (@ref runs_kernel) is split at the
/// least run of its lanes, as Poly splits it. Each copy is bit for bit Mono<K> with its settings (for a kernel with
/// runs, a scalar copy stepped at the lanes' split); the mix adds the lanes in lane order, unfused (a lane's gain
/// multiplies, then the sum adds), so the output is the Mono outputs' sum in that order. N = 4 StereoPair: left = lane
/// 0 + lane 2, right = lane 1 + lane 3; N = 2: left = lane 0, right = lane 1. The mix takes N samples at a time: their
/// N packs transpose into one pack per lane, which add as packs in lane order and store as one vector; the last n mod N
/// samples mix one at a time. A @ref stereo_output_kernel takes mix::Sum and renders `(in, left, right)`, each channel
/// summed so. A generator K has no input: it renders `(out)`, each lane a copy stepped on its own and the lanes mixed
/// as a processor's are, so one voice's partials can sit across the lanes (a harmonic bank in lanes of every fourth
/// harmonic, say).
template <poly_kernel K, std::size_t N, class Mix>
requires((processor_kernel<K> || generator_kernel<K>) && (N == 2 || N == 4))
class Bank : public detail::Copies<K, N> {
	static_assert(!has_memory<K>, "Bank does not point kernels at memory yet: Poly and Mono do");

	using Base = detail::Copies<K, N>;
	using V = Pack<f32, N>;
	using typename Base::PackedBlock;
	using typename Base::PackedCoefficients;
	using typename Base::PackedState;

public:
	using value_type = f32; ///< The sample type of its input and output blocks.
	using Base::configure;
	using Base::kStepsInPlace; ///< Whether a block steps the lanes' coefficients and state in place.
	using Base::on;
	using Base::reset;
	using Base::set_mode;
	using Base::state;

	/// @brief Lane @p lane's gain in the mix; a lane never set has gain 1.
	void set_gain(std::size_t lane, f32 gain)
	requires std::same_as<Mix, mix::Weighted>
	{
		assert(lane < N);
		gains_.set(lane, gain);
	}

	/// @brief One block into one output; the mode is dispatched once per block.
	void render_block(fp::Signal in, fp::Buffer out)
	requires(processor_kernel<K> && !std::same_as<Mix, mix::StereoPair> && !stereo_output_kernel<K>)
	{
		assert(out.size() == in.size());
		kernel_ops::dispatch_mode<K>(this->coefficients(), [&]<auto M> { run<M>(in, out.data(), nullptr); });
	}

	/// @brief One block of a generator K into one output; the mode is dispatched once per block.
	void render_block(fp::Buffer out)
	requires(generator_kernel<K> && !std::same_as<Mix, mix::StereoPair> && !stereo_output_kernel<K>)
	{
		kernel_ops::dispatch_mode<K>(this->coefficients(), [&]<auto M> { run_generator<M>(out); });
	}
	/// @brief One block into left and right; the mode is dispatched once per block.
	void render_block(fp::Signal in, fp::Buffer left, fp::Buffer right)
	requires processor_kernel<K> && std::same_as<Mix, mix::StereoPair> && (!stereo_output_kernel<K>)
	{
		assert(left.size() == in.size() && right.size() == in.size());
		kernel_ops::dispatch_mode<K>(this->coefficients(), [&]<auto M> { run<M>(in, left.data(), right.data()); });
	}

	/// @brief One block of a stereo-output K into left and right: each channel the lanes' outputs summed in lane order,
	/// as mix::Sum sums one output; the mode is dispatched once per block.
	void render_block(fp::Signal in, fp::Buffer left, fp::Buffer right)
	requires processor_kernel<K> && std::same_as<Mix, mix::Sum> && stereo_output_kernel<K>
	{
		assert(left.size() == in.size() && right.size() == in.size());
		kernel_ops::dispatch_mode<K>(this->coefficients(),
		                             [&]<auto M> { run_stereo<M>(in, left.data(), right.data()); });
	}

private:
	/// @brief One block of @p n samples, as spans: `body(c, s, block, i, end)` steps samples @p i to `end`, advancing
	/// @p i. A kernel with runs (@ref runs_kernel) is split at the least run of its lanes, as Poly splits it: the
	/// hooks work on the member state, each run's loop on a copy of what its step touches. Any other K takes one span,
	/// through with_block.
	template <class Body>
	[[gnu::always_inline]] void with_spans(std::size_t n, Body body) {
		if constexpr (runs_kernel<K>) {
			const PackedCoefficients c = this->coefficients();
			PackedState& kept = this->kept_state();
			const PackedBlock block = kernel_ops::prepare_block<K>(c, kept, n);
			std::size_t i = 0;
			while (i < n) {
				const std::size_t m = kernel_ops::run_length<K>(c, kept, n - i);
				kernel_ops::prepare_run<K>(c, kept, m);
				PackedState looped = detail::looped(kept);
				body(c, looped, block, i, i + m);
				detail::copy_stepped(kept, looped);
			}
		}
		else {
			this->with_block(n, [&](const PackedCoefficients& c, PackedState& s, const PackedBlock& block) {
				std::size_t i = 0;
				body(c, s, block, i, n);
			});
		}
	}

	/// A stereo-output K's block: each channel's N samples transposed and summed as @ref mix_frames sums one output.
	template <auto M>
	void run_stereo(fp::Signal in, f32* left, f32* right) {
		const V unit{1.f};
		with_spans(in.size(), [&](const PackedCoefficients& c, PackedState& s, const PackedBlock& block, std::size_t& i,
		                          std::size_t end) {
			for (; i + N <= end; i += N) {
				Frames l;
				Frames r;
				for (std::size_t t = 0; t < N; ++t) {
					const StereoOf<V> y = kernel_ops::step_at<K, M>(c, block, s, V{in[i + t]});
					l[t] = y.left;
					r[t] = y.right;
				}
				mix_frames(l, unit, left, nullptr, i);
				mix_frames(r, unit, right, nullptr, i);
			}
			for (; i < end; ++i) {
				const StereoOf<V> y = kernel_ops::step_at<K, M>(c, block, s, V{in[i]});
				mix_one(y.left, unit, left, nullptr, i);
				mix_one(y.right, unit, right, nullptr, i);
			}
		});
	}

	/// N samples' outputs: element t is every lane's output for the t-th of them.
	using Frames = std::array<V, N>;

	/// One block into @p first (the output, or left) and @p second (right, for StereoPair): N samples at a time, the
	/// last n mod N one at a time.
	template <auto M>
	void run(fp::Signal in, f32* first, f32* second) {
		const V gains = gains_;
		with_spans(in.size(), [&](const PackedCoefficients& c, PackedState& s, const PackedBlock& block, std::size_t& i,
		                          std::size_t end) {
			for (; i + N <= end; i += N) {
				Frames y;
				for (std::size_t t = 0; t < N; ++t) {
					y[t] = kernel_ops::step_at<K, M>(c, block, s, V{in[i + t]});
				}
				mix_frames(y, gains, first, second, i);
			}
			for (; i < end; ++i) {
				mix_one(kernel_ops::step_at<K, M>(c, block, s, V{in[i]}), gains, first, second, i);
			}
		});
	}

	/// A generator K's block into @p out: N samples at a time, the last n mod N one at a time, mixed as @ref run mixes.
	template <auto M>
	void run_generator(fp::Buffer out) {
		const V gains = gains_;
		with_spans(out.size(), [&](const PackedCoefficients& c, PackedState& s, const PackedBlock& block,
		                           std::size_t& i, std::size_t end) {
			for (; i + N <= end; i += N) {
				Frames y;
				for (std::size_t t = 0; t < N; ++t) {
					y[t] = kernel_ops::step_at<K, M>(c, block, s);
				}
				mix_frames(y, gains, out.data(), nullptr, i);
			}
			for (; i < end; ++i) {
				mix_one(kernel_ops::step_at<K, M>(c, block, s), gains, out.data(), nullptr, i);
			}
		});
	}
	/// Mixes the outputs @p y of samples @p i … i + N − 1 into @p first (and @p second): the N packs transpose into
	/// one per lane, which add as packs in lane order.
	[[gnu::always_inline]] static void mix_frames(Frames y, V gains, f32* first, f32* second, std::size_t i) {
		if constexpr (std::same_as<Mix, mix::Weighted>) {
			for (V& frame : y) {
				frame = frame * gains;
			}
		}
		transpose(y); // y[l] = lane l's outputs for the N samples
		if constexpr (std::same_as<Mix, mix::StereoPair>) {
			if constexpr (N == 4) {
				(y[0] + y[2]).store(first + i);
				(y[1] + y[3]).store(second + i);
			}
			else {
				y[0].store(first + i);
				y[1].store(second + i);
			}
		}
		else {
			V total = y[0];
			for (std::size_t l = 1; l < N; ++l) {
				total = total + y[l];
			}
			total.store(first + i);
		}
	}

	/// Mixes the outputs @p y of sample @p i into @p first (and @p second), as @ref mix_frames does each sample.
	[[gnu::always_inline]] static void mix_one(V y, V gains, f32* first, f32* second, std::size_t i) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		if constexpr (std::same_as<Mix, mix::Weighted>) {
			y = y * gains;
		}
		if constexpr (std::same_as<Mix, mix::StereoPair>) {
			if constexpr (N == 4) {
				first[i] = y.get(0) + y.get(2);
				second[i] = y.get(1) + y.get(3);
			}
			else {
				first[i] = y.get(0);
				second[i] = y.get(1);
			}
		}
		else {
			first[i] = sum(y);
		}
	}

	V gains_{1.f}; ///< Weighted: each lane's gain; 1 until set_gain.
};

} // namespace deluge::dsp
