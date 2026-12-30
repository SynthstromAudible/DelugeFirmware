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

/// @file
/// @brief The float voice pool's stage contract: what one stage of a voice chain declares so the pool can hold it in
/// packed banks, start it at note on, write its per-block controls and render it a block at a time.
export module deluge.instruments.modern.audio.pool:stage;

import std.compat;
import deluge.dsp.core;
import deluge.dsp.drivers;
import deluge.dsp.vector;

export namespace deluge::instruments::modern::audio::pool {

/// @brief The slots a pool keeps beyond its polyphony for parts fading out, so a note that steals starts on its sample
/// while the part it stole fades.
inline constexpr std::size_t kFadeSlots = 4;

/// @brief How a pool takes a new Shared: an edit crosses held parts over to it in one block; a change the budget makes
/// switches them where they are.
enum class Change : uint8_t { Crossfade, InPlace };

/// @brief What a stage starts a part from.
struct NoteOn {
	dsp::f32 note = 60.f;      ///< MIDI note, fractional.
	dsp::f32 velocity = 1.f;   ///< 0 to 1.
	uint32_t unison_part = 0;  ///< This part's index in its voice.
	uint32_t unison_count = 1; ///< The voice's parts.
	uint32_t offset = 0;       ///< The sample of the next block it starts on.
	uint32_t slot = 0;         ///< The part's pool slot, set by the pool when the part takes it.
};

/// @brief A pool's line scratch, in floats: a block of four lanes' columns (a Poly4 bank's parts rendered alone),
/// then a line stage's own per-block work (the modal voice's accumulator).
inline constexpr std::size_t kLineScratchFloats = 1024;

/// @brief The lines a pool's slots own, one region of @p stride bytes each, for stages that keep a per-part line (a
/// delay line): a region belongs to the slot, not the lane, so a part's line survives its lane moves untouched.
struct Lines {
	std::byte* base = nullptr;   ///< Slot 0's region.
	std::size_t stride = 0;      ///< Bytes from one slot's region to the next.
	dsp::f32* scratch = nullptr; ///< kLineScratchFloats of the pool's own, for a line stage's per-block work.
	/// @return The region of the slot @p ref − 1, or null for @p ref 0. A line stage keeps its part's slot plus one
	/// (NoteOn::slot + 1) in its state, so a parked lane, value-initialised, touches no line.
	[[nodiscard]] constexpr std::byte* at(uint32_t ref) const {
		return ref == 0 ? nullptr : base + (std::size_t{ref - 1} * stride);
	}
};

/// @brief A stage with sound values a part takes at its start (an envelope's program): its `SettingsT`.
template <class S>
concept has_settings = requires { typename S::SettingsT; };

/// @brief No settings: a stage without SettingsT has this in the pool's settings tuple.
struct NoSettings {
	bool operator==(const NoSettings&) const = default;
};

} // namespace deluge::instruments::modern::audio::pool

namespace deluge::instruments::modern::audio::pool::detail {
template <class S>
struct SettingsOf {
	using Type = NoSettings;
};
template <has_settings S>
struct SettingsOf<S> {
	using Type = S::SettingsT;
};
} // namespace deluge::instruments::modern::audio::pool::detail

export namespace deluge::instruments::modern::audio::pool {

/// @brief A stage's settings: its SettingsT, or NoSettings.
template <class S>
using settings_t = detail::SettingsOf<S>::Type;

/// @brief A stage that starts a part from its note: `coefficients` and `start` take the sound's settings between
/// the Shared and the note when the stage has them.
template <class S>
concept starts_parts =
    (!has_settings<S> && requires(const S::Shared& shared, const NoteOn& on) {
	    { S::coefficients(shared, on) } -> std::same_as<typename S::template CoefficientsT<dsp::f32>>;
	    { S::start(shared, on) } -> std::same_as<typename S::template StateT<dsp::f32>>;
    }) || (has_settings<S> && requires(const S::Shared& shared, const settings_t<S>& settings, const NoteOn& on) {
	    { S::coefficients(shared, settings, on) } -> std::same_as<typename S::template CoefficientsT<dsp::f32>>;
	    { S::start(shared, settings, on) } -> std::same_as<typename S::template StateT<dsp::f32>>;
    });

/// @brief A stage with a line per part: its render_block also takes the pool's Lines. It renders a whole block
/// (it has no step form), so it sits before any fused tail; its state keeps NoteOn::slot + 1 (Lines::at).
template <class S>
concept has_lines =
    requires(const S::Shared& shared, const S::template CoefficientsT<dsp::f32>& coefficients,
	         const S::template BlockT<dsp::f32>& block, S::template StateT<dsp::f32>& state, std::span<dsp::f32> io,
	         const Lines& lines) { S::render_block(shared, coefficients, block, state, io, lines); };

/// @brief One stage of a pool's chain.
/// @details `Shared` is the sound's code-path choices (modes, shapes, the rate, table views), the same for every lane
/// and compared (`==`) so the pool knows which stages an edit changes; `SettingsT`, when a stage has one, is the
/// sound's values a part takes at its start; `CoefficientsT` is built at the part's note on; `BlockT` is written by the
/// pool every block; `StateT` carries from block to block. The three templates declare `fields` (f32 and u32 members)
/// so a lane moves between banks of any width. A value-initialised lane renders silence stably: that is a parked lane.
template <class S>
concept pool_stage = std::equality_comparable<typename S::Shared> && starts_parts<S>
                     && (requires(const S::Shared& shared, const S::template CoefficientsT<dsp::f32>& coefficients,
                                  const S::template BlockT<dsp::f32>& block, S::template StateT<dsp::f32>& state,
                                  std::span<dsp::f32> io) { S::render_block(shared, coefficients, block, state, io); }
                         || has_lines<S>)
                     && dsp::declares_fields<typename S::template CoefficientsT<dsp::f32>>
                     && dsp::declares_fields<typename S::template CoefficientsT<dsp::Pack<dsp::f32, 4>>>
                     && dsp::declares_fields<typename S::template BlockT<dsp::f32>>
                     && dsp::declares_fields<typename S::template BlockT<dsp::Pack<dsp::f32, 4>>>
                     && dsp::declares_fields<typename S::template StateT<dsp::f32>>
                     && dsp::declares_fields<typename S::template StateT<dsp::Pack<dsp::f32, 4>>>;

/// @return A part's coefficients for @p on, under @p shared and @p settings.
template <class S>
[[nodiscard]] S::template CoefficientsT<dsp::f32> coefficients_for(const typename S::Shared& shared,
                                                                   const settings_t<S>& settings, const NoteOn& on) {
	if constexpr (has_settings<S>) {
		return S::coefficients(shared, settings, on);
	}
	else {
		return S::coefficients(shared, on);
	}
}
/// @return A part's start state for @p on, under @p shared and @p settings.
template <class S>
[[nodiscard]] S::template StateT<dsp::f32> start_for(const typename S::Shared& shared, const settings_t<S>& settings,
                                                     const NoteOn& on) {
	if constexpr (has_settings<S>) {
		return S::start(shared, settings, on);
	}
	else {
		return S::start(shared, on);
	}
}

/// @brief A stage that reacts to its part's release (an envelope, whose program says where a release goes), @p at
/// samples into the next block: at once for 0, else on that sample (a countdown that ends a run).
template <class S>
concept has_release =
    requires(const S::Shared& shared, const S::template CoefficientsT<dsp::f32>& coefficients,
	         S::template StateT<dsp::f32>& state, uint32_t at) { S::release(shared, coefficients, state, at); };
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

} // namespace deluge::instruments::modern::audio::pool

namespace deluge::instruments::modern::audio::pool::detail {
/// @brief Accepts any stepper: what steppable_stage hands with_stepper to check it.
struct AnyStepper {
	template <class T>
	void operator()(const T& /*stepper*/) const {}
};
} // namespace deluge::instruments::modern::audio::pool::detail

export namespace deluge::instruments::modern::audio::pool {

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

/// @brief Whether a pool's Mono banks step their fused tail four samples at a time in closed form (look_ahead_stepper):
/// as the chain says (kChainLooksAhead), or forced on or off (benches and specs).
enum class LookAhead : uint8_t {
	ByChain, ///< kChainLooksAhead<Chain>.
	On,      ///< Always: a Mono bank's look-ahead tail, wherever its steppers have the forms.
	Off,     ///< Never: today's loop, bit for bit.
};

/// @brief Whether chain @p Chain's Mono banks look ahead by default. False unless a chain's header specialises it,
/// beside the cold rig measurement that showed its look-ahead Mono bank cheaper; such a chain holds its Mono banks to
/// 2^-17 of the exact render, not bit for bit.
template <class Chain>
inline constexpr bool kChainLooksAhead = false;

/// @brief A stage's stepper that also steps four samples at once in closed form (dsp::look_ahead_kernel), so a Mono
/// bank's fused tail can step it a group at a time.
/// @details `look(coefficients, block, prepared)` builds what holds for the bank's block (`LookT`); after each
/// prepare_run of the stage, `look_run(look, coefficients, state)` adds what holds for that run;
/// `step4(look, coefficients, block, prepared, state, x)` takes the four samples entering the stage (a generator
/// ignores them) and returns the four leaving it, leaving the state four samples on, within the kernels' bounds of
/// four `step`s. A stepper declares these only on a path whose kernels have look-ahead forms.
template <class St, class S>
concept look_ahead_stepper = requires(const S::template CoefficientsT<dsp::f32>& c,
                                      const S::template BlockT<dsp::f32>& b, const S::template StepT<dsp::f32>& p,
                                      S::template StateT<dsp::f32>& s, St::LookT& look, dsp::Pack<dsp::f32, 4> x) {
	{ St::look(c, b, p) } -> std::same_as<typename St::LookT>;
	St::look_run(look, c, s);
	{ St::step4(std::as_const(look), c, b, p, s, x) } -> std::same_as<dsp::Pack<dsp::f32, 4>>;
};

} // namespace deluge::instruments::modern::audio::pool
