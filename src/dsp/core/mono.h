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
#include "dsp/core/mode.h"
#include "dsp/core/poly_kernel.h"
#include "dsp/core/stereo_vector.h"
#include "dsp/core/types.h"
#include "dsp/core/vector_step.h"
#include <algorithm>
#include <argon.hpp>
#include <argon/vectorize/for_each.hpp>
#include <array>
#include <cassert>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <utility>

/// @file
/// @brief Mono<K>: a kernel as a mono component, and the only loop a kernel runs in.
namespace deluge::dsp {

/// @brief A kernel as a mono component: one Coefficients, one State; the only loop.
/// @tparam K The kernel. Mono<K> is a @ref generator, @ref processor or @ref mixer to match K's step arity; a staged
/// kernel makes a @ref block_processor only. A control kernel is rejected at the class: it has no per-sample loop,
/// and `Control` wraps it.
/// @details
/// **Per block.** `render_block` calls K's `prepare(coefficients, state, n)` once, when K declares one (otherwise the
/// block is an EmptyBlock), then, for a moded kernel, dispatches once on `coefficients().mode` through with_mode.
/// Inside that one dispatch a single loop runs every sample in the block's mode, so a mode change set by
/// `configure` takes effect at the next block, and State carries across it untouched. The loop steps the kernel's loop
/// state (@ref loop_state_t); the rest of the State is `prepare`'s and the events'.
///
/// **Runs.** A block of a kernel with runs (@ref runs_kernel) is rendered as runs inside that one dispatch:
/// `run_length` for what is left, `prepare_run` for that many on the member State, the loop over them.
///
/// **The loop** is chosen from K's step type:
/// - `step_type == value_type` (a Q<F> or StereoSample): a raw-pointer index loop, one `step` per sample.
/// - `QVec<F>` over Q<F> blocks: `argon::vectorize::for_each` counting the samples, one `step` per vector.
/// - StereoVector over StereoSample blocks: `argon::vectorize::for_each_interleaved<std::int32_t, 2>` over the
///   interleaved frames' words, de-interleaved on load and re-interleaved on store, one `step` per vector of frames.
///
/// **The partial last vector.** On the vector loops a block that is not a lane multiple ends with one partial step,
/// whose lanes past the end load as zero and are never stored; Argon gives that step its own type, which is how it is
/// told apart. A kernel that declares kPartialStepAdvancesByCount gets its counted `step(…, ActiveLanes{count})` on
/// that step, with the step's active-lane count, so its state advances by exactly the samples rendered; every other
/// step, and every step of a kernel that does not declare it, calls the plain `step`, which advances by a whole
/// vector. Every step loads before it stores, so the input and output blocks may be the same buffer. The distinction
/// by type holds on NEON (and SIMDe); on Helium (MVE) every step is predicated, so whole steps would also arrive
/// counted, with `n` equal to the lane count.
///
/// **Its own block loop.** A scalar kernel declaring `mono_block` (@ref has_mono_block) has that called in place of
/// the loop of `step`, after `prepare` and inside the one mode dispatch, on the same local loop state. It computes
/// what the loop would, bit for bit, in another order: the arithmetic that does not depend on the sample before taken
/// four samples a pack ahead of the recurrence that does.
///
/// **Staged kernels** have no loop here: `render_block` calls `process(coefficients, state, in, out)` once, or
/// `process<M>` through with_mode when the kernel is moded, through @ref kernel_ops::process_at. A staged kernel does
/// its per-block work in `process`, so one that declares `prepare` is rejected. `process` keeps the in-place promise
/// itself: @ref staged_kernel requires it to give the same result when `in` and `out` are the same buffer.
///
/// **Single samples.** `render(…)` is a one-sample block: it builds one-sample spans and runs a whole block's
/// `prepare`, dispatch and loop, which costs several `std::span` constructions per call. It is a convenience for tests
/// and for control-rate values, not for per-sample use in shipping code: a component renders blocks, and a kernel that
/// needs another kernel per sample nests it and calls it through @ref kernel_ops.
///
/// **Inlining.** The app inlines only the cheapest calls (an inline threshold of 5), so `render`, `render_block`, the
/// loop and every lambda handed to Argon are `[[gnu::always_inline]]`:
/// nothing sits between the block loop and the kernel's own always-inline `step`.
template <kernel K>
requires(!control_kernel<K>)
class Mono {
	using Coefficients = typename K::Coefficients;        ///< K's coefficients, computed on configure.
	using State = typename K::State;                      ///< K's state, carried from block to block.
	using LoopState = loop_state_t<K>;                    ///< The part of K's State the loop steps.
	using Block = kernel_block_t<K>;                      ///< K's per-block values, or EmptyBlock.
	using step_type = typename K::step_type;              ///< What one `step` takes and returns.
	using Context = typename detail::context_of<K>::type; ///< K's per-block context, or detail::NoContext.
	/// @brief Whether the step may run: always, unless K's Memory reports that it points at nothing yet.
	[[nodiscard]] [[gnu::always_inline]] bool memory_ready() const {
		if constexpr (memory_reports_validity<K>) {
			return memory_.valid();
		}
		else {
			return true;
		}
	}

	/// K's Memory, or an empty placeholder for a kernel without one.
	using MemoryOrNone = decltype([] {
		if constexpr (has_memory<K>) {
			return kernel_memory_t<K>{};
		}
		else {
			return detail::NoContext{};
		}
	}());

public:
	using value_type = K::value_type; ///< A block's sample: a Q<F> or StereoSample.

	/// @brief Value-initialised Coefficients and State{}.
	Mono() = default;

	/// @brief Configured from @p settings, with State{}.
	/// @param settings The kernel's settings, turned into Coefficients once.
	explicit Mono(const typename K::Settings& settings) : coefficients_{K::coefficients(settings)} {}

	/// @brief Store the coefficients for @p settings; they apply from the next block, State untouched.
	/// @param settings The kernel's settings.
	void configure(const typename K::Settings& settings) { coefficients_ = K::coefficients(settings); }

	/// @brief The coefficients from the last configure, including any owner-facing values the kernel exposes.
	/// @return The current Coefficients.
	[[nodiscard]] const Coefficients& coefficients() const { return coefficients_; }

	/// @brief Return to the reset State: State{}, or whatever K's `static void reset(State&)` quirk sets when K
	/// declares one.
	void reset() { detail::reset_state<K>(state_); }

	/// @brief Point the kernel at owner-held storage, which every later step reads and writes. Set it outside the
	/// render (in the owner's audio-excluded section); Mono never reads, writes or frees what it points at.
	/// @param memory The view, a default-constructed Memory until set.
	void set_memory(const MemoryOrNone& memory)
	requires has_memory<K>
	{
		memory_ = memory;
	}

	/// @brief The storage the kernel is pointed at.
	[[nodiscard]] const MemoryOrNone& memory() const
	requires has_memory<K>
	{
		return memory_;
	}

	/// @brief The kernel's state between blocks.
	/// @return The current State.
	[[nodiscard]] const State& state() const { return state_; }

	/// @brief Run the event @p Event on the state: with the coefficients when it takes them, else without.
	/// @tparam Event A function taking K's State by non-const reference, and optionally its Coefficients first, as
	/// @ref Control::on accepts. A staged kernel's `on` is the same.
	/// @param args The event's own arguments, after the coefficients and state.
	/// @return What @p Event returns, a reference included.
	template <auto Event, typename... A>
	[[gnu::always_inline]] decltype(auto) on(A&&... args) {
		return detail::run_event<K, Event>(coefficients_, state_, std::forward<A>(args)...);
	}

	/// @brief Generate one sample: a one-sample block, so one `prepare(…, 1)` and one mode dispatch per call.
	/// @details A convenience for tests and control rate, not for per-sample use in shipping code (see **Single
	/// samples** in the class documentation); a vector kernel renders it as the partial step of a block of one,
	/// so a stateful vector kernel that does not declare kPartialStepAdvancesByCount advances by a whole vector on
	/// every call.
	/// @return The next sample.
	[[gnu::always_inline]] value_type render()
	requires generator_kernel<K> && (!has_context<K>) && (!stereo_output_kernel<K>)
	{
		value_type out{};
		render_block(Buffer<value_type>{&out, 1});
		return out;
	}

	/// @brief Fill @p out with the next `out.size()` samples.
	/// @param out The block to fill, every sample of it.
	[[gnu::always_inline]] void render_block(Buffer<value_type> out)
	requires generator_kernel<K> && (!has_context<K>) && (!stereo_output_kernel<K>)
	{
		auto none = memory_or_none();
		run_block(none, out);
	}

	/// @brief Fill @p out from a generator kernel with a Context, drawing on @p context through a block-local copy.
	/// @param out The block to fill.
	/// @param context The owner's context: copied in before the block and written back once after it.
	[[gnu::always_inline]] void render_block(Buffer<value_type> out, Context& context)
	requires generator_kernel<K> && has_context<K> && (!stereo_output_kernel<K>)
	{
		Context local = context;
		run_block(local, out);
		context = local;
	}

	/// @brief Process one sample: a one-sample block, so one `prepare(…, 1)` and one mode dispatch per call.
	/// @details A convenience for tests and control rate, not for per-sample use in shipping code (see **Single
	/// samples** in the class documentation); a vector kernel renders it as the partial step of a block of one,
	/// so a stateful vector kernel that does not declare kPartialStepAdvancesByCount advances by a whole vector on
	/// every call.
	/// @param x The input sample.
	/// @return The output sample.
	[[gnu::always_inline]] value_type render(value_type x)
	requires processor_kernel<K> && (!has_context<K>) && (!stereo_output_kernel<K>)
	{
		value_type out{};
		render_block(Signal<value_type>{&x, 1}, Buffer<value_type>{&out, 1});
		return out;
	}

	/// @brief Process `out.size()` samples of @p in into @p out.
	/// @param in At least `out.size()` samples; may be the same buffer as @p out.
	/// @param out The block to fill, every sample of it.
	[[gnu::always_inline]] void render_block(Signal<value_type> in, Buffer<value_type> out)
	requires(processor_kernel<K> && !has_context<K> && !stereo_output_kernel<K>) || staged_kernel<K>
	{
		if constexpr (staged_kernel<K>) {
			kernel_ops::dispatch_mode<K>(coefficients_, [&]<auto M> [[gnu::always_inline]] () {
				kernel_ops::process_at<K, M>(coefficients_, state_, in.first(out.size()), out);
			});
		}
		else {
			auto none = memory_or_none();
			run_block(none, out, in);
		}
	}

	/// @brief Process one sample through a processor kernel with a Context.
	/// @param x The input sample.
	/// @param context The owner's context, drawn on and written back.
	/// @return The output sample.
	[[gnu::always_inline]] value_type render(value_type x, Context& context)
	requires processor_kernel<K> && has_context<K> && (!stereo_output_kernel<K>)
	{
		value_type out{};
		render_block(Signal<value_type>{&x, 1}, Buffer<value_type>{&out, 1}, context);
		return out;
	}

	/// @brief Process @p in into @p out through a processor kernel with a Context, drawing on @p context through a
	/// block-local copy.
	/// @param in At least `out.size()` samples; may be the same buffer as @p out.
	/// @param out The block to fill.
	/// @param context The owner's context: copied in before the block and written back once after it.
	[[gnu::always_inline]] void render_block(Signal<value_type> in, Buffer<value_type> out, Context& context)
	requires processor_kernel<K> && has_context<K> && (!stereo_output_kernel<K>)
	{
		Context local = context;
		run_block(local, out, in);
		context = local;
	}

	/// @brief Mix one pair of samples: a one-sample block, so one `prepare(…, 1)` and one mode dispatch per call.
	/// @details A convenience for tests and control rate, not for per-sample use in shipping code (see **Single
	/// samples** in the class documentation); a vector kernel renders it as the partial step of a block of one.
	/// A mixer kernel cannot declare kPartialStepAdvancesByCount, so a stateful vector mixer advances a whole vector
	/// on every call.
	/// @param a,b The pair of input samples.
	/// @return The mixed sample.
	[[gnu::always_inline]] value_type render(value_type a, value_type b)
	requires mixer_kernel<K> && (!has_context<K>) && (!stereo_output_kernel<K>)
	{
		value_type out{};
		render_block(Signal<value_type>{&a, 1}, Signal<value_type>{&b, 1}, Buffer<value_type>{&out, 1});
		return out;
	}

	/// @brief Mix `out.size()` samples of @p a and @p b into @p out.
	/// @param a,b At least `out.size()` samples each; either may be the same buffer as @p out.
	/// @param out The block to fill, every sample of it.
	[[gnu::always_inline]] void render_block(Signal<value_type> a, Signal<value_type> b, Buffer<value_type> out)
	requires mixer_kernel<K> && (!has_context<K>) && (!stereo_output_kernel<K>)
	{
		auto none = memory_or_none();
		run_block(none, out, a, b);
	}

	/// @brief Mix @p a and @p b into @p out through a mixer kernel with a Context, drawing on @p context through a
	/// block-local copy.
	/// @param a At least `out.size()` samples.
	/// @param b At least `out.size()` samples.
	/// @param out The block to fill.
	/// @param context The owner's context: copied in before the block and written back once after it.
	[[gnu::always_inline]] void render_block(Signal<value_type> a, Signal<value_type> b, Buffer<value_type> out,
	                                         Context& context)
	requires mixer_kernel<K> && has_context<K> && (!stereo_output_kernel<K>)
	{
		Context local = context;
		run_block(local, out, a, b);
		context = local;
	}

	/// @brief Fill @p left and @p right with the next `left.size()` frames of a stereo-output generator.
	/// @param left,right The blocks to fill, the same length.
	[[gnu::always_inline]] void render_block(Buffer<value_type> left, Buffer<value_type> right)
	requires generator_kernel<K> && stereo_output_kernel<K> && (!has_context<K>)
	{
		run_stereo_block(left, right);
	}

	/// @brief Process @p in into @p left and @p right through a stereo-output processor.
	/// @param in At least `left.size()` samples; may be the same buffer as either output.
	/// @param left,right The blocks to fill, the same length.
	[[gnu::always_inline]] void render_block(Signal<value_type> in, Buffer<value_type> left, Buffer<value_type> right)
	requires processor_kernel<K> && stereo_output_kernel<K> && (!has_context<K>)
	{
		run_stereo_block(left, right, in);
	}

	/// @brief Mix @p a and @p b into @p left and @p right through a stereo-output mixer.
	/// @param a,b At least `left.size()` samples each; either may be the same buffer as either output.
	/// @param left,right The blocks to fill, the same length.
	[[gnu::always_inline]] void render_block(Signal<value_type> a, Signal<value_type> b, Buffer<value_type> left,
	                                         Buffer<value_type> right)
	requires mixer_kernel<K> && stereo_output_kernel<K> && (!has_context<K>)
	{
		run_stereo_block(left, right, a, b);
	}

private:
	/// @brief Render one block of a stereo-output kernel into @p left and @p right, as @ref run_block renders one
	/// output: `prepare` once, one mode dispatch, one scalar loop on local copies written back after the block.
	template <typename... In>
	[[gnu::always_inline]] void run_stereo_block(Buffer<value_type> left, Buffer<value_type> right, In... in) {
		static_assert(detail::scalar_step_kernel<K>, "a stereo-output kernel steps one f32 per channel");
		static_assert(!runs_kernel<K>, "a stereo-output block is prepared once: it does not split at runs");
		static_assert(!has_mono_block<K>, "mono_block is for a one-output scalar kernel");
		assert(right.size() == left.size());
		if (!memory_ready()) {
			std::fill(left.begin(), left.end(), value_type{});
			std::fill(right.begin(), right.end(), value_type{});
			return;
		}
		const Block block = kernel_ops::prepare_block<K>(coefficients_, state_, left.size());
		const Coefficients c = coefficients_;
		LoopState s = kernel_ops::loop_state<K>(state_);
		auto none = memory_or_none();
		const auto n = static_cast<std::ptrdiff_t>(left.size());
		kernel_ops::dispatch_mode<K>(c, [&]<auto M> [[gnu::always_inline]] {
			value_type* l = left.data();
			value_type* r = right.data();
			for (std::ptrdiff_t i = 0; i < n; ++i) {
				const auto y = kernel_ops::step_with<K, M>(c, block, s, none, in.data()[i]...);
				l[i] = y.left;
				r[i] = y.right;
			}
		});
		kernel_ops::loop_state<K>(state_) = s;
	}

	/// @brief Render one block of a stepping kernel: `prepare` once, one mode dispatch, one loop.
	/// @param out The block to fill.
	/// @param in The input blocks: none, one or two.
	/// @details `prepare` runs on the member State, so its writes (inside the loop state or out of it) are in place
	/// before the loop starts, and a `prepare` that is not inlined never sees a local's address. The loop then runs on
	/// local copies of the coefficients and of the loop state (@ref loop_state_t: the whole State unless K declares
	/// `kLoopState`), written back after the block, so they stay in registers: the output buffer may alias the
	/// component, which would otherwise force a reload and a store of the state on every step. The rest of the State
	/// is neither copied nor written. A kernel declaring `kStateInPlace` (see @ref detail::state_in_place_v) steps its
	/// member loop state directly instead: it is too large for registers, so the copy would only add a load and a
	/// store of all of it per block.
	template <typename Ctx, typename... In>
	[[gnu::always_inline]] void run_block(Ctx& context, Buffer<value_type> out, In... in) {
		if (!memory_ready()) {
			std::fill(out.begin(), out.end(), value_type{});
			return;
		}
		const Block block = kernel_ops::prepare_block<K>(coefficients_, state_, out.size());
		const Coefficients c = coefficients_;
		if constexpr (runs_kernel<K>) {
			kernel_ops::dispatch_mode<K>(c, [&]<auto M> [[gnu::always_inline]] {
				for (std::size_t i = 0; i < out.size();) {
					const std::size_t m = kernel_ops::run_length<K>(coefficients_, state_, out.size() - i);
					kernel_ops::prepare_run<K>(coefficients_, state_, m);
					State s = detail::looped(state_);
					scalar_loop<M>(c, block, s, context, out.data() + i, static_cast<std::ptrdiff_t>(m),
					               (in.data() + i)...);
					detail::copy_stepped(state_, s);
					i += m;
				}
			});
		}
		else if constexpr (detail::state_in_place_v<K>) {
			LoopState& s = kernel_ops::loop_state<K>(state_);
			kernel_ops::dispatch_mode<K>(
			    c, [&]<auto M> [[gnu::always_inline]] () { loop<M>(c, block, s, context, out, in...); });
		}
		else {
			LoopState s = kernel_ops::loop_state<K>(state_);
			kernel_ops::dispatch_mode<K>(
			    c, [&]<auto M> [[gnu::always_inline]] () { loop<M>(c, block, s, context, out, in...); });
			kernel_ops::loop_state<K>(state_) = s;
		}
	}

	/// @brief One vector step at mode @p M, counted on the partial last step when K declares
	/// kPartialStepAdvancesByCount.
	/// @param step The Argon loop step, full or partial.
	/// @param x The step's loaded inputs.
	template <auto M, typename Ctx, typename Step, typename... X>
	[[gnu::always_inline]] static step_type vector_step_at(const Coefficients& c, const Block& block, LoopState& s,
	                                                       Ctx& context, const Step& step, X... x) {
		if constexpr (partial_step_advances_by_count_v<K> && detail::is_partial_step_v<Step>) {
			return kernel_ops::step_with<K, M>(c, block, s, context, x...,
			                                   ActiveLanes{.n = static_cast<std::size_t>(step.count())});
		}
		else {
			return kernel_ops::step_with<K, M>(c, block, s, context, x...);
		}
	}

	/// @brief Fill @p out from the input blocks @p in (none, one or two), one `step` at mode @p M per sample or
	/// vector; the loop is picked from K's step type (see the class documentation).
	/// @details The blocks' pointers and length are read here, once, so that the loop itself touches only raw
	/// pointers.
	template <auto M, typename Ctx, typename... In>
	[[gnu::always_inline]] static void loop(const Coefficients& c, const Block& block, LoopState& s, Ctx& context,
	                                        Buffer<value_type> out, In... in) {
		static_assert(chains_of_v<K> == 1 || detail::vector_step_kernel<K>,
		              "kChains is for vector kernels: Mono runs chains only in its vector loop");
		static_assert(chains_of_v<K> == 1 || !has_context<K>,
		              "a chained step takes no context: step_chains would have to draw on it in chain order");
		static_assert(!has_mono_block<K> || detail::scalar_step_kernel<K>, "mono_block is for a scalar-step kernel");
		const auto n = static_cast<std::ptrdiff_t>(out.size());
		if constexpr (detail::scalar_step_kernel<K>) {
			scalar_loop<M>(c, block, s, context, out.data(), n, in.data()...);
		}
		else if constexpr (detail::vector_step_kernel<K>) {
			vector_loop<M>(c, block, s, context, out.data(), n, in.data()...);
		}
		else {
			interleaved_loop<M>(c, block, s, context, detail::interleaved(out), n, detail::interleaved(in)...);
		}
	}

	/// @brief One `step` per sample: @p n samples of @p src into @p dst; or K's own `mono_block` over them, when it
	/// declares one (@ref has_mono_block).
	template <auto M, typename Ctx, typename... Src>
	[[gnu::always_inline]] static void scalar_loop(const Coefficients& c, const Block& block, LoopState& s,
	                                               [[maybe_unused]] Ctx& context, value_type* dst, std::ptrdiff_t n,
	                                               const Src*... src) {
		if constexpr (has_mono_block<K>) {
			static_assert(!has_context<K> && !has_memory<K>, "mono_block takes no Context or Memory");
			if constexpr (detail::has_modes<K>) {
				K::template mono_block<M>(c, block, s, dst, n, src...);
			}
			else {
				K::mono_block(c, block, s, dst, n, src...);
			}
		}
		else {
			for (std::ptrdiff_t i = 0; i < n; ++i) {
				dst[i] = kernel_ops::step_with<K, M>(c, block, s, context, src[i]...);
			}
		}
	}

	/// @brief One `step` per vector of 32-bit samples: @p n samples of @p src into @p dst, the partial last vector
	/// included. A kernel declaring chains (@ref chains_of_v) steps every whole group of that many vectors through its
	/// `step_chains` first. The loop counts samples with `for_each<std::int32_t>`, whose steps load and store the
	/// samples through FixedVec (@ref detail::load_step).
	template <auto M, typename Ctx, typename... Src>
	[[gnu::always_inline]] static void vector_loop(const Coefficients& c, const Block& block, LoopState& s,
	                                               Ctx& context, value_type* dst, std::ptrdiff_t n, const Src*... src) {
		std::ptrdiff_t done = 0;
		if constexpr (chains_of_v<K> > 1) {
			constexpr std::ptrdiff_t kGroup = static_cast<std::ptrdiff_t>(chains_of_v<K>) * lanes_v<value_type>;
			constexpr auto kChainIndex = std::make_index_sequence<chains_of_v<K>>{};
			using Group = ChainVectors<step_type, chains_of_v<K>>;
			static_assert(steps_chains_v<M, PerInput<Src, Group>...>,
			              "a kernel declaring kChains provides step_chains(c, block, loop state, one ChainVectors per "
			              "input) returning ChainVectors<step_type, kChains>");
			for (; done + kGroup <= n; done += kGroup) {
				store_chains(kChainIndex, dst + done,
				             chain_step_at<M>(c, block, s, load_chains(kChainIndex, src + done)...));
			}
		}
		argon::vectorize::for_each<std::int32_t>(n - done, [&] [[gnu::always_inline]] (auto step) {
			detail::store_step(
			    step, dst + done,
			    vector_step_at<M>(c, block, s, context, step, detail::load_step<step_type>(step, src + done)...));
		});
	}

	/// @brief The chains_of_v<K> consecutive vectors at @p base.
	template <std::size_t... V>
	[[gnu::always_inline]] static ChainVectors<step_type, sizeof...(V)>
	load_chains(std::index_sequence<V...> /*chains*/, const value_type* base) {
		return {{detail::load_vector<step_type>(base + (static_cast<std::ptrdiff_t>(V) * lanes_v<value_type>))...}};
	}

	/// @brief Stores @p out's vectors at @p base, one after another.
	template <std::size_t... V>
	[[gnu::always_inline]] static void store_chains(std::index_sequence<V...> /*chains*/, value_type* base,
	                                                const ChainVectors<step_type, sizeof...(V)>& out) {
		(detail::store_vector(base + (static_cast<std::ptrdiff_t>(V) * lanes_v<value_type>), out.v[V]), ...);
	}

	/// @brief @p T once per input @p In: one group of vectors per input of the step.
	template <typename In, typename T>
	using PerInput = T;

	/// @brief Whether K's step_chains at mode @p M takes one group per input and returns a group.
	template <auto M, typename... G>
	static constexpr bool steps_chains_v = [] {
		using Group = ChainVectors<step_type, chains_of_v<K>>;
		if constexpr (detail::has_modes<K>) {
			return requires(const Coefficients& c, const Block& b, LoopState& s, const G&... g) {
				{ K::template step_chains<M>(c, b, s, g...) } -> std::same_as<Group>;
			};
		}
		else {
			return requires(const Coefficients& c, const Block& b, LoopState& s, const G&... g) {
				{ K::step_chains(c, b, s, g...) } -> std::same_as<Group>;
			};
		}
	}();

	/// @brief One chained step at mode @p M over one group of vectors per input.
	template <auto M, typename... G>
	[[gnu::always_inline]] static ChainVectors<step_type, chains_of_v<K>>
	chain_step_at(const Coefficients& c, const Block& block, LoopState& s, const G&... group) {
		if constexpr (detail::has_modes<K>) {
			return K::template step_chains<M>(c, block, s, group...);
		}
		else {
			return K::step_chains(c, block, s, group...);
		}
	}

	/// @brief One `step` per vector of stereo frames: @p n frames of the interleaved @p src into the interleaved
	/// @p dst, the partial last vector included.
	template <auto M, typename Ctx, typename... Src>
	[[gnu::always_inline]] static void interleaved_loop(const Coefficients& c, const Block& block, LoopState& s,
	                                                    Ctx& context, std::int32_t* dst, std::ptrdiff_t n,
	                                                    const Src*... src) {
		argon::vectorize::for_each_interleaved<std::int32_t, 2>(n, [&] [[gnu::always_inline]] (auto step) {
			const StereoVector frames =
			    vector_step_at<M>(c, block, s, context, step, detail::to_stereo(step.Load(src))...);
			step.Store(dst, {frames.l.raw(), frames.r.raw()});
		});
	}

	/// @brief The step's trailing argument for a kernel without a Context: a copy of its Memory, which @ref
	/// kernel_ops::step_with appends, or nothing.
	[[nodiscard]] [[gnu::always_inline]] auto memory_or_none() const {
		if constexpr (has_memory<K>) {
			return memory_;
		}
		else {
			return detail::NoContext{};
		}
	}

	Coefficients coefficients_{};                 ///< K's coefficients for the configured settings.
	[[no_unique_address]] MemoryOrNone memory_{}; ///< The owner-held storage K is pointed at, when it has Memory.
	State state_{};                               ///< K's state, carried from block to block.
};

} // namespace deluge::dsp
