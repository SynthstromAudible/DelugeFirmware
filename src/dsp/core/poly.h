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
#include "dsp/core/mode.h"
#include "dsp/core/pack.h"
#include "dsp/core/pack_f32.h"
#include "dsp/core/poly_kernel.h"
#include "dsp/core/sample.h"
#include "dsp/core/types.h"

#include <algorithm>
#include <array>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <type_traits>
#include <utility>

/// @file
/// @brief Poly<K, N>: N copies of a float kernel (processor, mixer or generator), one per NEON lane, each with its own
/// settings and its own signal.
namespace deluge::dsp {

/// @brief N copies of @p K stepped as one: each frame, lane l carries copy l's sample, and one step over
/// Pack<f32, N> steps them all.
/// @details **Settings per lane.** `configure(lane, settings)` runs K's scalar `coefficients` and writes the result
/// into that lane, so each lane's arithmetic is the scalar kernel's, bit for bit (the step pins its order).
/// **One mode.** Every lane runs one mode, dispatched once per block; a kernel without modes steps without dispatch.
/// **Per block.** A K that declares `prepare` has it called once, on the packed coefficients and state, before the
/// block's frames, as Mono does for one copy.
/// **Runs.** A block of a kernel with runs (@ref runs_kernel) is split at the least run of its lanes: `run_length` and
/// `prepare_run` take the packed coefficients and state. A parked lane is at rest, and splits nothing. A lane's
/// arithmetic is then that of a scalar copy stepped at the lanes' split; Mono alone takes its own runs.
/// **Memory.** A K whose Memory reports validity renders silence on every lane until set_memory gives it valid memory.
/// **Parking.** A fresh Poly has every lane parked; `configure` un-parks a lane. A parked lane is fed zero, its output
/// is not written, and its state is returned to K's reset state after every block; lanes share nothing, so it perturbs
/// no other. **Blocks.** Every unparked lane's input and output spans have the block's length (a parked lane's may be
/// empty); frames go in and out N at a time through a transpose, the last n mod N frames lane by lane. **Mode.**
/// Configure and set_mode set the mode; configure asserts it matches once any lane has been configured, and that
/// never clears, so the mode stays the last one set, even once every lane is parked. **Empty blocks.** A block with
/// every lane parked, or of length 0, steps nothing but still runs `prepare` with n = 0, as Mono does on an empty
/// block. **Generators.** A generator has no input: its `render_block` takes the outputs alone, and a parked lane's
/// state is stepped with the rest and reset after the block. **Mixers.** A mixer takes two inputs per lane, each
/// transposed as a processor's one is; a parked lane is fed zero on both. **Stereo output.** A
/// @ref stereo_output_kernel renders each form into a left and a right span per lane, each channel transposed out as
/// one output is.
template <poly_kernel K, std::size_t N>
requires(N == 2 || N == 4)
class Poly : public detail::Copies<K, N> {
	using Base = detail::Copies<K, N>;
	using V = Pack<f32, N>;
	using typename Base::PackedBlock;
	using typename Base::PackedCoefficients;
	using typename Base::PackedState;

	/// One bit per lane, lane l at bit l.
	using LaneMask = uint32_t;
	static constexpr LaneMask kEveryLane = (LaneMask{1} << N) - 1;
	/// K's Memory, or an empty placeholder for a kernel without one.
	struct NoMemory {};
	using MemoryOrNone = decltype([] {
		if constexpr (has_memory<K>) {
			return kernel_memory_t<K>{};
		}
		else {
			return NoMemory{};
		}
	}());

public:
	using Base::kStepsInPlace; ///< Whether a block steps the lanes' coefficients and state in place.
	using Base::on;
	using Base::reset;
	using Base::set_mode;
	using Base::state;

	/// @brief Sets lane @p lane from @p settings, and un-parks it. Its mode must be the lanes' mode once any lane is
	/// configured.
	void configure(std::size_t lane, const K::Settings& settings) {
		Base::configure(lane, settings);
		parked_ &= ~bit(lane);
	}
	/// @brief Lane @p lane at rest, fed zero, its output unwritten, until it is configured again. Its coefficients
	/// fields are cleared to K's `Coefficients{}`, so per-block work that reads every lane's (a modal bank's mode loop
	/// bound) costs nothing for it.
	void park(std::size_t lane) {
		reset(lane);
		Base::clear_lane_coefficients(lane);
		parked_ |= bit(lane);
	}
	/// @brief Whether lane @p lane is parked.
	[[nodiscard]] bool parked(std::size_t lane) const { return (parked_ & bit(lane)) != 0; }

	/// @brief Point every lane at owner-held storage, one Memory for all N, laid out as K defines (K locates its lane's
	/// share with lane_index). Set it outside the render; Poly never reads, writes or frees what it points at.
	void set_memory(const MemoryOrNone& memory)
	requires has_memory<K>
	{
		memory_ = memory;
	}
	/// @brief The storage the lanes are pointed at; a default-constructed Memory until set.
	[[nodiscard]] const MemoryOrNone& memory() const
	requires has_memory<K>
	{
		return memory_;
	}

	/// @brief One block: lane l reads @p in[l] and writes @p out[l]. Every unparked lane's spans have the same length;
	/// a parked lane's may be empty.
	void render_block(std::array<fp::Signal, N> in, std::array<fp::Buffer, N> out)
	requires processor_kernel<K> && (!stereo_output_kernel<K>)
	{
		render({in}, {out});
	}

	/// @brief One block of a stereo-output processor: lane l reads @p in[l] and writes @p left[l] and @p right[l].
	void render_block(std::array<fp::Signal, N> in, std::array<fp::Buffer, N> left, std::array<fp::Buffer, N> right)
	requires processor_kernel<K> && stereo_output_kernel<K>
	{
		render({in}, {left, right});
	}

	/// @brief One block of a mixer: lane l reads @p a[l] and @p b[l] and writes @p out[l]. Every unparked lane's spans
	/// have the same length; a parked lane's may be empty.
	void render_block(std::array<fp::Signal, N> a, std::array<fp::Signal, N> b, std::array<fp::Buffer, N> out)
	requires mixer_kernel<K> && (!stereo_output_kernel<K>)
	{
		render({a, b}, {out});
	}

	/// @brief One block of a stereo-output mixer: lane l reads @p a[l] and @p b[l] and writes @p left[l] and
	/// @p right[l].
	void render_block(std::array<fp::Signal, N> a, std::array<fp::Signal, N> b, std::array<fp::Buffer, N> left,
	                  std::array<fp::Buffer, N> right)
	requires mixer_kernel<K> && stereo_output_kernel<K>
	{
		render({a, b}, {left, right});
	}

	/// @brief One block of a generator: lane l writes @p out[l]. Every unparked lane's span has the same length; a
	/// parked lane's may be empty.
	void render_block(std::array<fp::Buffer, N> out)
	requires generator_kernel<K> && (!stereo_output_kernel<K>)
	{
		render({}, {out});
	}

	/// @brief One block of a stereo-output generator: lane l writes @p left[l] and @p right[l].
	void render_block(std::array<fp::Buffer, N> left, std::array<fp::Buffer, N> right)
	requires generator_kernel<K> && stereo_output_kernel<K>
	{
		render({}, {left, right});
	}

private:
	/// How many inputs K's step takes: none for a generator, one for a processor, two for a mixer.
	static constexpr std::size_t kInputs = [] {
		if constexpr (generator_kernel<K>) {
			return 0;
		}
		else if constexpr (processor_kernel<K>) {
			return 1;
		}
		else {
			return 2;
		}
	}();
	/// How many outputs K's step gives: two for a stereo-output kernel, else one.
	static constexpr std::size_t kOutputs = stereo_output_kernel<K> ? 2 : 1;
	using Inputs = std::array<std::array<fp::Signal, N>, kInputs>;
	using Outputs = std::array<std::array<fp::Buffer, N>, kOutputs>;

	/// Every lane's inputs and outputs, as pointers held in the loop's registers.
	struct LanePointers {
		std::array<std::array<const f32*, N>, kInputs> in;
		std::array<std::array<f32*, N>, kOutputs> out;
	};

	/// One block from @p in to @p out, whose unparked lanes' spans all have one length.
	void render(const Inputs& in, const Outputs& out) {
		const std::size_t n = block_length(out[0]);
		for ([[maybe_unused]] const auto& spans : in) {
			assert(block_length(spans) == n);
		}
		for ([[maybe_unused]] const auto& spans : out) {
			assert(block_length(spans) == n);
		}
		kernel_ops::dispatch_mode<K>(this->coefficients(), [&]<auto M> { run<M>(in, out, n); });
	}

	/// The length of the unparked lanes' spans in @p spans, which must agree; 0 when every lane is parked.
	template <class Span>
	[[nodiscard]] std::size_t block_length(const std::array<Span, N>& spans) const {
		std::size_t n = 0;
		bool first = true;
		for (std::size_t l = 0; l < N; ++l) {
			if (!parked(l)) {
				if (first) {
					n = spans[l].size();
					first = false;
				}
				assert(spans[l].size() == n);
			}
		}
		return n;
	}

	[[nodiscard]] static constexpr LaneMask bit(std::size_t lane) {
		assert(lane < N);
		return LaneMask{1} << lane;
	}

	template <auto M>
	void run(const Inputs& in, const Outputs& out, std::size_t n) {
		if constexpr (memory_reports_validity<K>) {
			if (!memory_.valid()) {
				silence(out); // no memory yet: the state untouched
				return;
			}
		}
		const LaneMask parked = parked_;
		const MemoryOrNone memory = memory_;
		const LanePointers p = lane_pointers(in, out);
		with_spans(n, parked,
		           [&](const PackedCoefficients& c, PackedState& s, const PackedBlock& block, std::size_t& i,
		               std::size_t end) {
			           for (; i + N <= end; i += N) {
				           step_frames<M>(c, block, s, memory, parked, p, i);
			           }
			           for (; i < end; ++i) {
				           step_frame<M>(c, block, s, memory, parked, p, i);
			           }
		           });
	}

	/// Zero on every unparked lane of @p out.
	void silence(const Outputs& out) const {
		for (const auto& spans : out) {
			for (std::size_t l = 0; l < N; ++l) {
				if (!parked(l)) {
					std::fill(spans[l].begin(), spans[l].end(), 0.f);
				}
			}
		}
	}

	/// Every lane's input and output pointers.
	[[nodiscard]] static LanePointers lane_pointers(const Inputs& in, const Outputs& out) {
		LanePointers p{};
		for (std::size_t l = 0; l < N; ++l) {
			for (std::size_t k = 0; k < kInputs; ++k) {
				p.in[k][l] = in[k][l].data();
			}
			for (std::size_t o = 0; o < kOutputs; ++o) {
				p.out[o][l] = out[o][l].data();
			}
		}
		return p;
	}

	/// @brief One block of @p n frames, as spans: `body(c, s, block, i, end)` steps frames @p i to `end`, advancing
	/// @p i; then the @p parked lanes go back to K's reset state.
	/// @details A kernel with runs (@ref runs_kernel) is split at the least run of its lanes: the hooks work on the
	/// member state, each run's loop on a copy of what its step touches, which has no address anything else could
	/// write through, so it stays in registers. Any other K takes one span, through with_block.
	template <class Body>
	[[gnu::always_inline]] void with_spans(std::size_t n, LaneMask parked, Body body) {
		const auto reset_parked = [parked](PackedState& s) {
			for (std::size_t l = 0; l < N; ++l) {
				if ((parked & bit(l)) != 0) {
					Base::reset_lane(s, l);
				}
			}
		};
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
			reset_parked(kept);
		}
		else {
			this->with_block(n, [&](const PackedCoefficients& c, PackedState& s, const PackedBlock& block) {
				std::size_t i = 0;
				body(c, s, block, i, n);
				reset_parked(s);
			});
		}
	}

	/// One step of every lane at frame values @p x, one V per input, then K's Memory when it has one, as one V per
	/// output.
	template <auto M, std::size_t... I>
	[[nodiscard]] [[gnu::always_inline]] static std::array<V, kOutputs>
	step_inputs(const PackedCoefficients& c, const PackedBlock& block, PackedState& s,
	            [[maybe_unused]] const MemoryOrNone& memory, const std::array<V, kInputs>& x,
	            std::index_sequence<I...> /*inputs*/) {
		const auto y = [&] [[gnu::always_inline]] {
			if constexpr (has_memory<K>) {
				return kernel_ops::step_at<K, M>(c, block, s, x[I]..., memory);
			}
			else {
				return kernel_ops::step_at<K, M>(c, block, s, x[I]...);
			}
		}();
		if constexpr (kOutputs == 2) {
			return {y.left, y.right};
		}
		else {
			return {y};
		}
	}

	/// N frames, i … i + N − 1, through a transpose in and out.
	template <auto M>
	[[gnu::always_inline]] static void step_frames(const PackedCoefficients& c, const PackedBlock& block,
	                                               PackedState& s, const MemoryOrNone& memory, LaneMask parked,
	                                               const LanePointers& p, std::size_t i) {
		// inputs[k][t] lane l = copy l's input k at sample i + t, after the transpose.
		std::array<std::array<V, N>, kInputs> inputs{};
		for (std::size_t k = 0; k < kInputs; ++k) {
			for (std::size_t l = 0; l < N; ++l) {
				inputs[k][l] = (parked & bit(l)) != 0 ? V{0.f} : V::load(p.in[k][l] + i);
			}
			transpose(inputs[k]);
		}
		// frames[o][t] lane l = copy l's output o at sample i + t, until the transpose.
		std::array<std::array<V, N>, kOutputs> frames{};
		for (std::size_t t = 0; t < N; ++t) {
			std::array<V, kInputs> x{};
			for (std::size_t k = 0; k < kInputs; ++k) {
				x[k] = inputs[k][t];
			}
			const std::array<V, kOutputs> y =
			    step_inputs<M>(c, block, s, memory, x, std::make_index_sequence<kInputs>{});
			for (std::size_t o = 0; o < kOutputs; ++o) {
				frames[o][t] = y[o];
			}
		}
		for (std::size_t o = 0; o < kOutputs; ++o) {
			transpose(frames[o]); // frames[o][l] = copy l's output o for samples i … i + N − 1
			for (std::size_t l = 0; l < N; ++l) {
				if ((parked & bit(l)) == 0) {
					frames[o][l].store(p.out[o][l] + i);
				}
			}
		}
	}

	/// One frame, i, lane by lane.
	template <auto M>
	[[gnu::always_inline]] static void step_frame(const PackedCoefficients& c, const PackedBlock& block, PackedState& s,
	                                              const MemoryOrNone& memory, LaneMask parked, const LanePointers& p,
	                                              std::size_t i) {
		std::array<V, kInputs> x{};
		for (std::size_t k = 0; k < kInputs; ++k) {
			x[k] = V{0.f};
			for (std::size_t l = 0; l < N; ++l) {
				if ((parked & bit(l)) == 0) {
					x[k].set(l, p.in[k][l][i]);
				}
			}
		}
		const std::array<V, kOutputs> y = step_inputs<M>(c, block, s, memory, x, std::make_index_sequence<kInputs>{});
		// Each live lane stored from the vector (a lane store), not read out to a scalar store: read out, the optimiser
		// moves the last arithmetic into each lane's branch as scalar code.
		for (std::size_t o = 0; o < kOutputs; ++o) {
			[&]<std::size_t... L>(std::index_sequence<L...>) __attribute__((always_inline)) {
				((((parked & bit(L)) == 0) ? y[o].template store_lane<L>(&p.out[o][L][i]) : void()), ...);
			}(std::make_index_sequence<N>{});
		}
	}

	[[no_unique_address]] MemoryOrNone
	    memory_{};                 ///< The owner-held storage every lane is pointed at, when K has Memory.
	LaneMask parked_ = kEveryLane; ///< The lanes held at rest, lane l at bit l: every lane until it is configured.
};

} // namespace deluge::dsp
