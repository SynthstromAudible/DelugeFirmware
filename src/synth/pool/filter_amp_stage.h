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
#include "dsp/core/pack_f32.h"
#include "dsp/core/poly_kernel.h"
#include "dsp/core/sample.h"
#include "dsp/float/envelope/envelope.h"
#include "dsp/float/envelope/vactrol.h"
#include "dsp/float/filter/low_pass_gate.h"
#include "dsp/float/filter/svf.h"
#include "dsp/float/osc/u32_pack.h"
#include "synth/pool/blep_voice.h"
#include "synth/pool/stage.h"

#include <algorithm>
#include <cmath>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <numbers>
#include <span>
#include <tuple>

/// @file
/// @brief FilterAmpStage: a voice's filter and amplifier as one pool stage, the SVF into the envelope amplifier or a
/// low-pass gate whose vactrol follows the envelope or is struck at note-on.
namespace deluge::synth::fp {

/// @brief What a sound's filter/amp runs.
enum class FilterAmpPath : uint8_t {
	SvfAmp,    ///< The SVF, then the envelope amplifier: SvfStage then AmpStage, bit for bit.
	LpgFollow, ///< The envelope times the level is the vactrol's target; the vactrol opens the low-pass gate.
	LpgStrike, ///< Note-on pings the vactrol, the gate's output times the level; the envelope is not used.
};
/// The paths a stage's step is made for.
using FilterAmpPaths = dsp::ModeList<FilterAmpPath::SvfAmp, FilterAmpPath::LpgFollow, FilterAmpPath::LpgStrike>;

/// @brief A vactrol's per-sample falling rates for a decay and a colour, both 0 to 1.
struct VactrolRates {
	dsp::f32 short_decay; ///< fp::Vactrol's short_decay.
	dsp::f32 decay_tail;  ///< fp::Vactrol's decay_tail.
};

/// @brief MI's voice rates per sample (its voice.cc's, for a block of one): `short_decay = 200/fs·2^(−96·decay/12)`,
/// `decay_tail = 20/fs·2^((−72·decay + 12·colour)/12) − short_decay`. @p decay and @p colour are clamped to [0, 1],
/// NaN taking 0.
[[nodiscard]] inline VactrolRates vactrol_rates(dsp::f32 decay, dsp::f32 colour, dsp::f32 sample_rate) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	const dsp::f32 d = decay >= 0.F ? std::min(decay, 1.F) : 0.F;
	const dsp::f32 c = colour >= 0.F ? std::min(colour, 1.F) : 0.F;
	const dsp::f32 short_decay = (200.F / sample_rate) * std::exp2((-96.F * d) / 12.F);
	const dsp::f32 tail = (20.F / sample_rate) * std::exp2(((-72.F * d) + (12.F * c)) / 12.F);
	return {.short_decay = short_decay, .decay_tail = tail - short_decay};
}

/// @brief The filter and amplifier as one stage, its path per sound (Shared).
/// @details **SvfAmp** steps `SvfStage`'s filter then `AmpStage`'s `(y·e)·gain`, in their operation order, so it is
/// those two stages bit for bit. **LpgFollow**: the envelope (the amp program the instrument hands the row: ENV 1's
/// when POOLED, a hold under HOLD, a gate under GATE) times the level is fp::Vactrol LEVEL's target; its state opens
/// fp::LowPassGate on the input. Under HOLD the target is the hold, so the gate sits open and the envelopes act after
/// the pool. **LpgStrike**: the part's start sets the vactrol rising (fp::Vactrol PING's rise by its attack, to 1,
/// then its fall); the gate's output times the level. The vactrol's rates, the gate's colour and the strike's attack
/// come per block. **The LPG paths run at a control rate** (kControlRate, 8 samples): at each control point the vactrol
/// steps once with MI's rates over the chunk (LpgFollow toward the envelope's last value times the level), and the
/// gate's gain, filter g and h, and bleed ramp linearly to the new point across the chunk, so no tangent or reciprocal
/// runs per sample. Against the per-sample kernels: 0.7 % RMS on a gated note; over the SVF and amplifier, one part's
/// gate costs 108 (LpgFollow) and 111 (LpgStrike) cycles a sample where per sample it cost 207 and 261
/// (docs/dev/a9_dsp_performance.md, "Pool stages"). Each lane keeps its own chunk phase; a run stops at any lane's
/// control point.
/// **A Shared change restarts the stage** (the pool rebuilds a stage whose Shared changed): a held part re-attacks, a
/// released one restarts its release, a struck one is struck again. Unlike today's AmpStage, whose empty Shared no
/// edit changes. A released part switched to SvfAmp or LpgFollow restarts its release from 0: it is cut over the
/// crossfade block.
/// **Finished** from the state alone, whatever the path: the envelope at rest and the vactrol closed (its level under
/// kSilent, not rising, no strike pending). On SvfAmp the vactrol never leaves rest, so that is AmpStage's test.
struct FilterAmpStage {
	using Envelope = dsp::fp::Envelope;
	using Svf = dsp::fp::Svf;
	using Vactrol = dsp::fp::Vactrol;
	using Lpg = dsp::fp::LowPassGate;

	/// The vactrol level under which a part has ended: −80 dB, where the gate passes at most 1e-4 of its input (the
	/// vactrol's long MI tail falls about one e-fold in 3 s at decay 1, so a lower floor would hold voices for
	/// seconds).
	static constexpr dsp::f32 kSilent = 1e-4F;

	/// @brief The sound's path and the SVF's response.
	struct Shared {
		FilterAmpPath path = FilterAmpPath::SvfAmp; ///< Every part's path.
		Svf::Mode svf = Svf::Mode::LOW_PASS;        ///< The SVF's response on SvfAmp.
		bool operator==(const Shared&) const = default;
	};
	/// @brief The amp program, which a part takes at its start (as AmpStage's).
	using SettingsT = AmpStage::SettingsT;
	template <class V>
	using CoefficientsT = Envelope::CoefficientsT<V>;
	/// @brief Every path's block values, written by the row every block.
	template <class V>
	struct BlockT {
		V gain{};                    ///< SvfAmp's gain after the envelope (1 from the rows).
		Svf::CoefficientsT<V> svf{}; ///< SvfAmp's filter.
		V level{};                   ///< The LPG's level: LpgFollow's target scale, LpgStrike's output gain.
		V colour{};                  ///< The gate's colour, 0 to 1.
		V short_decay{};             ///< The vactrol's falling rate (vactrol_rates).
		V decay_tail{};              ///< Its tail (vactrol_rates).
		V attack{};                  ///< LpgStrike's rise per sample: MI's 2·f0/fs for the part's note.
		// NOLINTNEXTLINE(readability-identifier-naming): `fields` is the name set_lane requires.
		static constexpr auto fields =
		    std::tuple{&BlockT::gain,        &BlockT::svf,        &BlockT::level, &BlockT::colour,
		               &BlockT::short_decay, &BlockT::decay_tail, &BlockT::attack};
	};
	/// The LPG paths' control rate: the vactrol steps and the gate's coefficients are worked out once per this many
	/// samples, and ramped across them (MI's voice runs its vactrol per 12-sample block).
	static constexpr std::size_t kControlRate = 8;

	/// @brief The LPG paths' gate: the vactrol, the ramps toward the last control point, the filter, and the block's
	/// control values (written by begin, read at each control point), over V.
	template <class V>
	struct GateT {
		V level{};  ///< The vactrol's s.
		V rising{}; ///< 1 while a strike rises, else 0.
		V e_last{}; ///< LpgFollow: the envelope's last value, the vactrol's target at the next control point.
		V gain{};   ///< The gate's gain, ramping.
		V g{};      ///< The filter's g, ramping.
		V h{};      ///< The filter's h, ramping.
		V bleed{};  ///< The bleed past the filter, ramping.
		V d_gain{}; ///< The ramps' per-sample steps.
		V d_g{};
		V d_h{};
		V d_bleed{};
		V s1{};          ///< The filter's band-pass integrator.
		V s2{};          ///< Its low-pass integrator.
		V chunk_left{};  ///< Samples to the next control point; 0 at one.
		V env_left{};    ///< Samples left in the envelope's own run; 0 when it must be prepared again.
		V block_left{};  ///< Samples left in the block: what the envelope's next run may span.
		V short_rate{};  ///< The block's: the vactrol's short decay over a chunk.
		V tail_rate{};   ///< Its tail over a chunk.
		V attack_rate{}; ///< A strike's rise over a chunk.
		V colour{};      ///< The gate's colour.
		V out_level{};   ///< The level: LpgFollow's target scale, LpgStrike's output gain.
		// NOLINTNEXTLINE(readability-identifier-naming): `fields` is the name set_lane requires.
		static constexpr auto fields =
		    std::tuple{&GateT::level,      &GateT::rising,     &GateT::e_last,    &GateT::gain,        &GateT::g,
		               &GateT::h,          &GateT::bleed,      &GateT::d_gain,    &GateT::d_g,         &GateT::d_h,
		               &GateT::d_bleed,    &GateT::s1,         &GateT::s2,        &GateT::chunk_left,  &GateT::env_left,
		               &GateT::block_left, &GateT::short_rate, &GateT::tail_rate, &GateT::attack_rate, &GateT::colour,
		               &GateT::out_level};
	};
	/// @brief Every path's state; only the path's is stepped.
	template <class V>
	struct StateT {
		Envelope::StateT<V> envelope{}; ///< SvfAmp's and LpgFollow's envelope.
		Svf::StateT<V> svf{};           ///< SvfAmp's filter.
		GateT<V> gate{};                ///< The LPG paths' vactrol and gate.
		// NOLINTNEXTLINE(readability-identifier-naming): `fields` is the name set_lane requires.
		static constexpr auto fields = std::tuple{&StateT::envelope, &StateT::svf, &StateT::gate};
	};
	/// @brief Nothing prepared per block for the step: the LPG's block values live in the gate's state.
	template <class V>
	using StepT = NoStep;

	/// @brief The part's program.
	[[nodiscard]] static CoefficientsT<dsp::f32> coefficients(const Shared& /*shared*/, const SettingsT& settings,
	                                                          const NoteOn& /*on*/) {
		return settings.program;
	}
	/// @brief From rest: SvfAmp and LpgFollow gate the envelope on, LpgStrike starts the vactrol rising at its first
	/// control point.
	[[nodiscard]] static StateT<dsp::f32> start(const Shared& shared, const SettingsT& settings, const NoteOn& /*on*/) {
		StateT<dsp::f32> state{};
		if (shared.path == FilterAmpPath::LpgStrike) {
			state.gate.rising = 1.F;
		}
		else {
			Envelope::gate_on(settings.program, state.envelope);
		}
		return state;
	}
	/// @brief Gated off as AmpStage is, at once for @p at 0, else on sample @p at of the next block, on every path:
	/// LpgStrike does not read its envelope, but a part gated on under another path and switched without a restart must
	/// still come to rest, or it would never finish.
	static void release(const Shared& /*shared*/, const CoefficientsT<dsp::f32>& coefficients, StateT<dsp::f32>& state,
	                    uint32_t at) {
		if (at == 0) {
			Envelope::gate_off(coefficients, state.envelope);
		}
		else {
			Envelope::gate_off_at(coefficients, state.envelope, at);
		}
	}
	/// @brief The envelope at rest and the vactrol closed (see the struct's description).
	[[nodiscard]] static bool finished(const StateT<dsp::f32>& state) {
		const bool envelope_done = state.envelope.index < 0.F && !(state.envelope.gap_left > 0.F);
		const bool vactrol_closed = state.gate.level < kSilent && !(state.gate.rising > 0.5F);
		return envelope_done && vactrol_closed;
	}

	/// @brief The envelope's block; on the LPG paths, the block's control values into the gate's state: the vactrol's
	/// rates through its own clamps, over a chunk, the colour and level clamped.
	template <class V>
	[[nodiscard]] static StepT<V> begin(const Shared& shared, const CoefficientsT<V>& coefficients,
	                                    const BlockT<V>& block, StateT<V>& state, std::size_t n) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		static_cast<void>(dsp::kernel_ops::prepare_block<Envelope>(coefficients, state.envelope, n));
		if (shared.path == FilterAmpPath::SvfAmp) {
			return {};
		}
		constexpr auto kChunk = static_cast<dsp::f32>(kControlRate);
		for (std::size_t l = 0; l < dsp::fp::kLanesOf<V>; ++l) {
			const Vactrol::Coefficients c =
			    Vactrol::coefficients({.attack = dsp::fp::lane_of(block.attack, l),
			                           .short_decay = dsp::fp::lane_of(block.short_decay, l),
			                           .decay_tail = dsp::fp::lane_of(block.decay_tail, l)});
			dsp::fp::put_lane(state.gate.short_rate, l, c.short_decay * kChunk);
			dsp::fp::put_lane(state.gate.tail_rate, l, c.decay_tail * kChunk);
			dsp::fp::put_lane(state.gate.attack_rate, l, c.attack * kChunk);
			dsp::fp::put_lane(state.gate.colour, l,
			                  Lpg::coefficients({.colour = dsp::fp::lane_of(block.colour, l)}).colour);
		}
		state.gate.out_level = dsp::clamp_lanes(dsp::or_if_nan(block.level, 0.F), 0.F, 1.F);
		// A block starts the envelope's run afresh (a release or a fade between blocks moves its gates).
		state.gate.env_left = V{0.F};
		state.gate.block_left = V{static_cast<dsp::f32>(n)};
		return {};
	}
	/// @brief The envelope's run, and on the LPG paths no further than any lane's next control point. There the
	/// envelope's own run is kept across control points (env_left), so it is worked out only where it ends.
	template <class V>
	[[nodiscard]] static std::size_t run_length(const Shared& shared, const CoefficientsT<V>& coefficients,
	                                            const StateT<V>& state, std::size_t n) {
		if (shared.path == FilterAmpPath::SvfAmp) {
			return dsp::kernel_ops::run_length<Envelope>(coefficients, state.envelope, n);
		}
		std::size_t m = envelope_due(state.gate)
		                    ? dsp::kernel_ops::run_length<Envelope>(coefficients, state.envelope, n)
		                    : std::min(n, lane_count(state.gate.env_left));
		for (std::size_t l = 0; l < dsp::fp::kLanesOf<V>; ++l) {
			const auto left = static_cast<std::size_t>(dsp::fp::lane_of(state.gate.chunk_left, l));
			m = std::min(m, left == 0 ? kControlRate : left);
		}
		return std::max<std::size_t>(m, 1);
	}
	/// @brief Enters the envelope's run of @p m samples. On the LPG paths the envelope enters its own run only where
	/// the last one ended, prepared for all of it (so it steps as AmpStage's does, whatever the control points); each
	/// lane at a control point steps its vactrol once and sets its ramps to the new point over the chunk; every lane
	/// counts the run off its chunk, the envelope's run and the block.
	template <class V>
	static void prepare_run(const Shared& shared, const CoefficientsT<V>& coefficients, StateT<V>& state,
	                        std::size_t m) {
		if (shared.path == FilterAmpPath::SvfAmp) {
			dsp::kernel_ops::prepare_run<Envelope>(coefficients, state.envelope, m);
			return;
		}
		GateT<V>& gate = state.gate;
		if (envelope_due(gate)) {
			const std::size_t run =
			    dsp::kernel_ops::run_length<Envelope>(coefficients, state.envelope, lane_count(gate.block_left));
			dsp::kernel_ops::prepare_run<Envelope>(coefficients, state.envelope, run);
			gate.env_left = V{static_cast<dsp::f32>(run)};
		}
		control_point(shared.path == FilterAmpPath::LpgStrike, gate);
		const V samples{static_cast<dsp::f32>(m)};
		gate.chunk_left = gate.chunk_left - samples;
		gate.env_left = gate.env_left - samples;
		gate.block_left = gate.block_left - samples;
	}

	/// @brief One sample on path @p P (with the SVF's response @p M on SvfAmp).
	template <FilterAmpPath P, Svf::Mode M>
	struct Stepper {
		template <class V>
		[[nodiscard, gnu::always_inline]] static V step(const CoefficientsT<V>& coefficients, const BlockT<V>& block,
		                                                const StepT<V>& /*prepared*/, StateT<V>& state, V x) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
			if constexpr (P == FilterAmpPath::SvfAmp) {
				const V y = Svf::template step<M, V>(block.svf, dsp::EmptyBlock{}, state.svf, x);
				return (y * Envelope::template step<V>(coefficients, dsp::EmptyBlock{}, state.envelope)) * block.gain;
			}
			else {
				if constexpr (P == FilterAmpPath::LpgFollow) {
					state.gate.e_last = Envelope::template step<V>(coefficients, dsp::EmptyBlock{}, state.envelope);
				}
				const V y = gate_step(state.gate, x);
				return P == FilterAmpPath::LpgStrike ? y * state.gate.out_level : y;
			}
		}
		/// @brief SvfAmp's look-ahead forms (look_ahead_stepper): the SVF's for the block, the envelope's for its run.
		/// The LPG paths have none (their control points and vactrol step exactly), so their steppers do not satisfy
		/// it.
		struct SvfAmpLook {
			Svf::LookAhead svf{};
			Envelope::LookAhead envelope{};
		};
		using LookT = SvfAmpLook;
		[[nodiscard]] static LookT look(const CoefficientsT<dsp::f32>& /*coefficients*/, const BlockT<dsp::f32>& block,
		                                const StepT<dsp::f32>& /*prepared*/)
		requires(P == FilterAmpPath::SvfAmp)
		{
			return {.svf = Svf::template look_ahead<M>(block.svf)};
		}
		static void look_run(LookT& look, const CoefficientsT<dsp::f32>& /*coefficients*/,
		                     const StateT<dsp::f32>& state)
		requires(P == FilterAmpPath::SvfAmp)
		{
			look.envelope = Envelope::look_ahead(state.envelope);
		}
		/// @brief Four samples through the SVF, then times the envelope, times the gain, both in closed form.
		[[nodiscard, gnu::always_inline]] static dsp::Pack<dsp::f32, 4>
		step4(const LookT& look, const CoefficientsT<dsp::f32>& /*coefficients*/, const BlockT<dsp::f32>& block,
		      const StepT<dsp::f32>& /*prepared*/, StateT<dsp::f32>& state, dsp::Pack<dsp::f32, 4> x)
		requires(P == FilterAmpPath::SvfAmp)
		{
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
			using Q = dsp::Pack<dsp::f32, 4>;
			const Q y = Svf::step4(look.svf, state.svf, x);
			return (y * Envelope::step4(look.envelope, state.envelope)) * Q{block.gain};
		}
	};
	/// @brief Calls @p f with the stepper of the sound's path (and response).
	template <class F>
	[[gnu::always_inline]] static void with_stepper(const Shared& shared, const F& f) {
		dsp::with_mode<FilterAmpPaths>(
		    shared.path,
		    // NOLINTNEXTLINE(readability-redundant-lambda-parameter-list): the attribute needs the list
		    [&]<FilterAmpPath P>() __attribute__((always_inline)) {
			    if constexpr (P == FilterAmpPath::SvfAmp) {
				    dsp::with_mode<Svf::Modes>(
				        shared.svf,
				        // NOLINTNEXTLINE(readability-redundant-lambda-parameter-list): the attribute needs the list
				        [&]<Svf::Mode M>() __attribute__((always_inline)) { f(Stepper<P, M>{}); });
			    }
			    else {
				    f(Stepper<P, Svf::Mode::LOW_PASS>{});
			    }
		    });
	}
	/// @brief @p io through the path in place: begin, then the envelope's runs, each stepping a loop copy of what the
	/// step touches.
	template <class V>
	static void render_block(const Shared& shared, const CoefficientsT<V>& coefficients, const BlockT<V>& block,
	                         StateT<V>& state, std::span<V> io) {
		const std::size_t n = io.size();
		const StepT<V> prepared = begin(shared, coefficients, block, state, n);
		with_stepper(shared, [&]<class St>(const St& /*stepper*/) {
			std::size_t i = 0;
			while (i < n) {
				const std::size_t m = run_length(shared, coefficients, state, n - i);
				prepare_run(shared, coefficients, state, m);
				StateT<V> looped = dsp::detail::looped(state);
				for (const std::size_t end = i + m; i < end; ++i) {
					io[i] = St::template step<V>(coefficients, block, prepared, looped, io[i]);
				}
				dsp::detail::copy_stepped(state, looped);
			}
		});
	}

private:
	/// @brief Whether the envelope's run has ended on any lane (they share one: it is prepared for all lanes at once).
	template <class V>
	[[nodiscard]] static bool envelope_due(const GateT<V>& gate) {
		for (std::size_t l = 0; l < dsp::fp::kLanesOf<V>; ++l) {
			if (dsp::fp::lane_of(gate.env_left, l) < 0.5F) {
				return true;
			}
		}
		return false;
	}
	/// @brief A count every lane holds alike (the envelope's run, the block), as samples.
	template <class V>
	[[nodiscard]] static std::size_t lane_count(V count) {
		return static_cast<std::size_t>(dsp::fp::lane_of(count, 0));
	}

	/// MI's vactrol rise over a chunk of kControlRate = 8: 0.6 per 12 samples, 1 − 0.4^(8/12) = 1 − ∛0.16.
	static constexpr auto kRiseRate = static_cast<dsp::f32>(1.0 - dsp::fp::detail::nth_root(0.16, 3));
	static_assert(kControlRate == 8, "kRiseRate is worked out for a chunk of 8");

	/// @brief The lanes at a control point (chunk_left 0) step their vactrol once, MI's rates over the chunk: a strike
	/// rises by its attack to 1 then falls; LpgFollow falls or rises toward the envelope's last value times the level.
	/// Their gain, g, h and bleed then ramp from where they are to the new point's over the chunk.
	template <class V>
	[[gnu::always_inline]] static void control_point(bool strike, GateT<V>& gate) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		using dsp::reciprocal;
		using dsp::select;
		const V zero{0.F};
		const V one{1.F};
		const auto at = gate.chunk_left < V{0.5F};
		V level = gate.level;
		V rising = gate.rising;
		V target{};
		if (strike) {
			const auto rising_now = rising > V{0.5F};
			const V raised = level + gate.attack_rate;
			const auto topped = raised >= one;
			level = select(rising_now, select(topped, one, raised), level);
			rising = select(rising_now, select(topped, zero, one), zero);
			target = select(rising > V{0.5F}, level, zero);
		}
		else {
			target = dsp::clamp_lanes(dsp::or_if_nan(gate.e_last * gate.out_level, 0.F), 0.F, 1.F);
		}
		const V error = target - level;
		const V level_2 = level * level;
		const V falling = dsp::clamp_lanes(gate.short_rate + ((one - (level_2 * level_2)) * gate.tail_rate), 0.F, 1.F);
		level = level + (select(error > zero, V{kRiseRate}, falling) * error);
		// The gate at the new point, as fp::LowPassGate works it out from the vactrol's s.
		constexpr dsp::f32 kPi = std::numbers::pi_v<dsp::f32>;
		constexpr auto kDirty =
		    static_cast<dsp::f32>(3.736e-01 * std::numbers::pi * std::numbers::pi * std::numbers::pi);
		constexpr dsp::f32 kR = 1.F / 0.4F;
		const V s_2 = level * level;
		const V f = (V{0.003F} + (V{0.3F} * (s_2 * s_2))) + (gate.colour * V{0.04F});
		const V g = f * (V{kPi} + ((V{kDirty} * f) * f));
		const V h = reciprocal((one + (V{kR} * g)) + (g * g));
		const V tail = one - level;
		const V tail_2 = tail * tail;
		const V bleed = ((tail_2 + ((one - tail_2) * gate.colour)) * gate.colour) * gate.colour;
		const V per_sample{1.F / static_cast<dsp::f32>(kControlRate)};
		gate.level = select(at, level, gate.level);
		gate.rising = select(at, rising, gate.rising);
		gate.d_gain = select(at, (level - gate.gain) * per_sample, gate.d_gain);
		gate.d_g = select(at, (g - gate.g) * per_sample, gate.d_g);
		gate.d_h = select(at, (h - gate.h) * per_sample, gate.d_h);
		gate.d_bleed = select(at, (bleed - gate.bleed) * per_sample, gate.d_bleed);
		gate.chunk_left = select(at, V{static_cast<dsp::f32>(kControlRate)}, gate.chunk_left);
	}

	/// @brief One sample through the gate: the ramps a step on, the input (held to ±16, NaN taking 0) times the gain,
	/// through the filter at g and h (stmlib's SVF low-pass, Q 0.4), the bleed mixed back.
	template <class V>
	[[nodiscard, gnu::always_inline]] static V gate_step(GateT<V>& gate, V x_in) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		using dsp::min;
		using dsp::select;
		constexpr dsp::f32 kR = 1.F / 0.4F;
		gate.gain = gate.gain + gate.d_gain;
		gate.g = gate.g + gate.d_g;
		gate.h = gate.h + gate.d_h;
		gate.bleed = gate.bleed + gate.d_bleed;
		const V x = min(select(x_in > V{-16.F}, x_in, select(x_in < V{-15.F}, V{-16.F}, V{0.F})), V{16.F});
		const V u = x * gate.gain;
		const V hp = (((u - (V{kR} * gate.s1)) - (gate.g * gate.s1)) - gate.s2) * gate.h;
		const V bp = (gate.g * hp) + gate.s1;
		gate.s1 = (gate.g * hp) + bp;
		const V lp = (gate.g * bp) + gate.s2;
		gate.s2 = (gate.g * bp) + lp;
		return lp + ((u - lp) * gate.bleed);
	}
};

static_assert(steppable_stage<FilterAmpStage>);

} // namespace deluge::synth::fp
