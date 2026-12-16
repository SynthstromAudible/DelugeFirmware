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

#include "dsp/core/kernel.h"
#include "dsp/core/pack.h"
#include "dsp/core/pack_f32.h"
#include "dsp/core/poly_kernel.h"
#include "dsp/core/sample.h"
#include "dsp/core/types.h"

#include <concepts>
#include <cstddef>
#include <span>

/// @file
/// @brief Sample lanes: one voice's consecutive samples in the lanes of a pack (lane l is sample i + l), against the
/// voice lanes of Poly (lane l is voice l). The sample_kernel contract, the one loop that renders a block so
/// (sample_render), and SampleLanes<K, N>, a kernel placed so.
/// @details **Exact.** A sample-laned voice computes what its per-sample form computes, bit for bit. Lane l starts at
/// the state after l samples, reached by l calls of the kernel's `advance` (which moves the state one sample as `step`
/// does, the same ramp adds in the same order, computing no output). A pack's step is one `step` of every lane, then N
/// − 1 `advance`s, so a ramp adds its step N times in sequence, never N·step once. That is why only a kernel whose
/// state's next value depends on its state and block alone (never on its input or output) can opt in: memoryless
/// shapers, not filters, envelopes or feedback.
/// **Look-ahead.** A linear recurrence whose coefficients hold for a while (a filter's for a block, an envelope's for
/// a run) is, over N steps, one fixed linear map: samples n+1…n+N follow in closed form from the state at n and the N
/// inputs. That is a second opt-in, not exact: see look_ahead_kernel.
namespace deluge::dsp {

/// @brief A kernel with a look-ahead form beside its exact `step`: a per-hold setup returning `K::LookAhead` (the
/// constant packs, built from its coefficients, or from its state where a run sets the map, once per hold) and a
/// `step4(look_ahead, state, x)` that takes four inputs as one Pack<f32, 4> (a processor; a generator takes none),
/// returns the four outputs and leaves the state at sample n + 4.
/// @details The form rounds differently from four `step`s, so it is held to a bound, `K::kLookAheadBound`, which the
/// kernel's doc states (against its exact steps, or against itself in double where the steps' own rounding is larger)
/// and its spec holds over long holds. The exact `step` stays the reference; look-ahead never replaces it.
template <class K>
concept look_ahead_kernel =
    requires {
	    typename K::LookAhead;
	    { K::kLookAheadBound } -> std::convertible_to<f32>;
    }
    && (requires(const K::LookAhead& l, K::State& s, Pack<f32, 4> x) {
	       { K::step4(l, s, x) } -> std::same_as<Pack<f32, 4>>; // a processor
       }
       || requires(const K::LookAhead& l, K::State& s) {
	          { K::step4(l, s) } -> std::same_as<Pack<f32, 4>>; // a generator
          });

/// @brief A poly kernel whose state moves on without its signal, so its consecutive samples can step as one pack: it
/// declares `template <class V> static void advance(const BlockT<V>&, StateT<V>&)` (or over its Block and State).
template <class K>
concept sample_kernel = poly_kernel<K> && !runs_kernel<K> && !has_memory<K> && !stereo_output_kernel<K>
                        && (processor_kernel<K> || generator_kernel<K>)
                        && requires(const kernel_block_t<K>& b, K::State& s) { K::advance(b, s); };

/// @brief What sample_render steps: a scalar `State` with `fields`, its form over packs (`StateOver<V>`), and a
/// `step` and an `advance` over each. `step(state, x)` returns one sample (a generator's ignores @p x, fed zero) and
/// moves the state one sample; `advance(state)` moves it as `step` does, computing no output.
template <class L, std::size_t N>
concept sample_stepper =
    requires(const L& lanes, L::State& s, L::template StateOver<Pack<f32, N>>& ps, f32 x, Pack<f32, N> px) {
	    { lanes.step(s, x) } -> std::same_as<f32>;
	    { lanes.step(ps, px) } -> std::same_as<Pack<f32, N>>;
	    lanes.advance(s);
	    lanes.advance(ps);
    };

namespace detail {
template <std::size_t N, bool kHasInput, class L>
[[gnu::always_inline]] inline void sample_render_from(const L& lanes, typename L::State& state, std::span<f32> out,
                                                      const f32* in) {
	using V = Pack<f32, N>;
	using PackedState = L::template StateOver<V>;
	const std::size_t n = out.size();
	f32* const dst = out.data();
	std::size_t i = 0;
	typename L::State s = state;
	if (n >= N) {
		// Lane l at sample l: the state advanced l times.
		PackedState ps{};
		typename L::State walk = s;
		for (std::size_t l = 0; l < N; ++l) {
			set_lane(ps, l, walk);
			if (l + 1 < N) {
				lanes.advance(walk);
			}
		}
		for (; i + N <= n; i += N) {
			V x{0.F};
			if constexpr (kHasInput) {
				x = V::load(in + i); // loaded before the store: in may be out
			}
			const V y = lanes.step(ps, x);
			for (std::size_t k = 1; k < N; ++k) {
				lanes.advance(ps);
			}
			y.store(dst + i);
		}
		s = get_lane<typename L::State>(ps, 0); // lane 0 now holds the state at sample i
	}
	for (; i < n; ++i) {
		dst[i] = lanes.step(s, kHasInput ? in[i] : 0.F);
	}
	state = s;
}
} // namespace detail

/// @brief @p out.size() samples of @p in (which may be @p out) through @p lanes, N consecutive samples a pack: the
/// whole packs as one step plus N − 1 advances each, the last n mod N samples one at a time. @p state is the state
/// before the block, and after it on return: bit for bit what n scalar steps leave.
template <std::size_t N, class L>
requires sample_stepper<L, N> && (N == 2 || N == 4)
[[gnu::always_inline]] inline void sample_render(const L& lanes, typename L::State& state, std::span<f32> out,
                                                 const f32* in) {
	detail::sample_render_from<N, true>(lanes, state, out, in);
}

/// @brief As sample_render with an input, for a generator: each step is fed zero.
template <std::size_t N, class L>
requires sample_stepper<L, N> && (N == 2 || N == 4)
[[gnu::always_inline]] inline void sample_render(const L& lanes, typename L::State& state, std::span<f32> out) {
	detail::sample_render_from<N, false>(lanes, state, out, nullptr);
}

/// @brief One copy of @p K whose lanes are N consecutive samples: what Mono<K> renders, bit for bit, N samples a step.
/// @details Per block, K's `prepare` runs on the scalar state as Mono's does, and on a broadcast copy of the state
/// before it for the packs' block (the same arithmetic in every lane, so each lane's block is the scalar one); then
/// one sample_render. The mode is dispatched once per block.
template <sample_kernel K, std::size_t N>
requires(N == 2 || N == 4)
class SampleLanes {
	using V = Pack<f32, N>;
	using Coefficients = K::Coefficients;
	using State = K::State;
	using Block = kernel_block_t<K>;
	using PackedCoefficients = K::template CoefficientsT<V>;
	using PackedState = K::template StateT<V>;
	using PackedBlock = kernel_block_over_t<K, V>;

public:
	/// @brief Store the coefficients for @p settings; they apply from the next block, the state untouched.
	void configure(const K::Settings& settings) { coefficients_ = K::coefficients(settings); }
	/// @brief Back to K's reset state.
	void reset() { detail::reset_state<K>(state_); }
	/// @brief The state between blocks.
	[[nodiscard]] const State& state() const { return state_; }

	/// @brief `out.size()` samples of @p in into @p out.
	void render_block(fp::Signal in, fp::Buffer out)
	requires processor_kernel<K>
	{
		render<true>(out, in.data());
	}

	/// @brief Fills @p out.
	void render_block(fp::Buffer out)
	requires generator_kernel<K>
	{
		render<false>(out, nullptr);
	}

private:
	/// K at mode M over this block, as sample_render steps it.
	template <auto M>
	struct Stepper {
		using State = K::State;
		template <class W>
		using StateOver = K::template StateT<W>;

		const Coefficients* c;
		const Block* b;
		const PackedCoefficients* pc;
		const PackedBlock* pb;

		[[nodiscard, gnu::always_inline]] f32 step(State& s, f32 x) const {
			if constexpr (processor_kernel<K>) {
				return kernel_ops::step_at<K, M>(*c, *b, s, x);
			}
			else {
				return kernel_ops::step_at<K, M>(*c, *b, s);
			}
		}
		[[nodiscard, gnu::always_inline]] V step(PackedState& s, V x) const {
			if constexpr (processor_kernel<K>) {
				return kernel_ops::step_at<K, M>(*pc, *pb, s, x);
			}
			else {
				return kernel_ops::step_at<K, M>(*pc, *pb, s);
			}
		}
		[[gnu::always_inline]] void advance(State& s) const { K::advance(*b, s); }
		[[gnu::always_inline]] void advance(PackedState& s) const { K::advance(*pb, s); }
	};

	template <bool kHasInput>
	[[gnu::always_inline]] void render(fp::Buffer out, const f32* in) {
		PackedCoefficients pc{};
		PackedState before{};
		for (std::size_t l = 0; l < N; ++l) {
			set_lane(pc, l, coefficients_);
			set_lane(before, l, state_);
		}
		const PackedBlock pb = kernel_ops::prepare_block<K>(pc, before, out.size());
		const Block b = kernel_ops::prepare_block<K>(coefficients_, state_, out.size());
		kernel_ops::dispatch_mode<K>(coefficients_, [&]<auto M> [[gnu::always_inline]] {
			const Stepper<M> lanes{.c = &coefficients_, .b = &b, .pc = &pc, .pb = &pb};
			if constexpr (kHasInput) {
				sample_render<N>(lanes, state_, out, in);
			}
			else {
				sample_render<N>(lanes, state_, out);
			}
		});
	}

	Coefficients coefficients_{};
	State state_{};
};

} // namespace deluge::dsp
