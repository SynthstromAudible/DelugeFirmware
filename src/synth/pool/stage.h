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

#include "dsp/core/pack_f32.h"
#include "dsp/core/poly_kernel.h"
#include "dsp/core/sample.h"

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <span>
#include <tuple>

/// @file
/// @brief The float voice pool's stage contract: what one stage of a voice chain declares so the pool can hold it in
/// packed banks, start it at note on, write its per-block controls and render it a block at a time.
namespace deluge::synth::fp {

/// @brief What a stage starts a part from.
struct NoteOn {
	dsp::f32 note = 60.f;      ///< MIDI note, fractional.
	dsp::f32 velocity = 1.f;   ///< 0 to 1.
	uint32_t unison_part = 0;  ///< This part's index in its voice.
	uint32_t unison_count = 1; ///< The voice's parts.
	uint32_t offset = 0;       ///< The sample of the next block it starts on.
};

/// @brief One stage of a pool's chain.
/// @details `Shared` is the sound's, the same for every lane; `CoefficientsT` is built at the part's note on;
/// `BlockT` is written by the pool every block; `StateT` carries from block to block. The three templates declare
/// `fields` (f32 and u32 members) so a lane moves between banks of any width. A value-initialised lane renders
/// silence stably: that is a parked lane.
template <class S>
concept pool_stage =
    requires(const S::Shared& shared, const NoteOn& on, const S::template CoefficientsT<dsp::f32>& coefficients,
             const S::template BlockT<dsp::f32>& block, S::template StateT<dsp::f32>& state, std::span<dsp::f32> io) {
	    { S::coefficients(shared, on) } -> std::same_as<typename S::template CoefficientsT<dsp::f32>>;
	    { S::start(shared, on) } -> std::same_as<typename S::template StateT<dsp::f32>>;
	    S::render_block(shared, coefficients, block, state, io);
    }
    && dsp::detail::declares_fields<typename S::template CoefficientsT<dsp::f32>>
    && dsp::detail::declares_fields<typename S::template CoefficientsT<dsp::Pack<dsp::f32, 4>>>
    && dsp::detail::declares_fields<typename S::template BlockT<dsp::f32>>
    && dsp::detail::declares_fields<typename S::template BlockT<dsp::Pack<dsp::f32, 4>>>
    && dsp::detail::declares_fields<typename S::template StateT<dsp::f32>>
    && dsp::detail::declares_fields<typename S::template StateT<dsp::Pack<dsp::f32, 4>>>;

/// @brief A stage that reacts to its part's release (an envelope, whose program says where a release goes), @p at
/// samples into the next block: at once for 0, else on that sample (a countdown that ends a run).
template <class S>
concept has_release =
    requires(const S::Shared& shared, const S::template CoefficientsT<dsp::f32>& coefficients,
             S::template StateT<dsp::f32>& state, uint32_t at) { S::release(shared, coefficients, state, at); };
/// @brief A stage that fades its part out when the pool steals or culls it, or a choke ends it, @p at samples into the
/// next block as has_release's.
template <class S>
concept has_fade =
    requires(const S::Shared& shared, S::template StateT<dsp::f32>& state, uint32_t at) { S::fade(shared, state, at); };
/// @brief A stage that says when its part has finished sounding.
template <class S>
concept has_finished = requires(const S::template StateT<dsp::f32>& state) {
	{ S::finished(state) } -> std::same_as<bool>;
};

/// @brief No values prepared per block: what begin() returns for a stage that prepares none.
struct NoStep {
	// NOLINTNEXTLINE(readability-identifier-naming): `fields` as every pool type declares it.
	static constexpr auto fields = std::tuple<>{};
};

namespace detail {
/// @brief Accepts any stepper: what steppable_stage hands with_stepper to check it.
struct AnyStepper {
	template <class T>
	void operator()(const T& /*stepper*/) const {}
};
} // namespace detail

/// @brief A stage's step form over lanes of @p V: begin, run_length and prepare_run as steppable_stage says.
template <class S, class V>
concept steps_over = requires(const S::Shared& shared, const S::template CoefficientsT<V>& coefficients,
                              const S::template BlockT<V>& block, S::template StateT<V>& state, std::size_t n) {
	typename S::template StepT<V>;
	{ S::begin(shared, coefficients, block, state, n) } -> std::same_as<typename S::template StepT<V>>;
	{ S::run_length(shared, coefficients, state, n) } -> std::same_as<std::size_t>;
	S::prepare_run(shared, coefficients, state, n);
};

/// @brief A stage that also renders one sample at a time, as dsp::Chain steps its parts, so a bank can run it fused
/// with its neighbours.
/// @details `begin(shared, coefficients, block, state, n)` prepares a bank's block (`StepT`, often NoStep);
/// `run_length(shared, coefficients, state, n)` is the samples, at most @p n, before any lane changes (n for a stage
/// without runs); `prepare_run(shared, coefficients, state, m)` enters that run of @p m samples. A bank calls them
/// only where the stage's last run ended, so a stage's runs are its own however its neighbours' split the loop.
/// `with_stepper(shared, f)` calls `f(stepper)` once, the stepper's `step<V>(coefficients, block, prepared, state, x)
/// -> V` having the stage's mode fixed (a moded stage chooses it from Shared there, once a block); a generator ignores
/// x. Its render_block is the same steps: begin, then its runs. The stepper's own form is checked where a bank steps
/// it (with_stepper hands it to a callable, so a requires-expression cannot name it).
template <class S>
concept steppable_stage = pool_stage<S> && steps_over<S, dsp::f32> && steps_over<S, dsp::Pack<dsp::f32, 4>>
                          && requires(const S::Shared& shared) { S::with_stepper(shared, detail::AnyStepper{}); };

} // namespace deluge::synth::fp
