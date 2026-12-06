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
#include <span>
#include <tuple>

/// @file
/// @brief FilterAmpStage: a voice's filter and amplifier as one pool stage, the SVF into the envelope amplifier or a
/// low-pass gate whose vactrol follows the envelope or is struck at note-on.
namespace deluge::synth::fp {

/// @brief What a sound's filter/amp runs.
enum class FilterAmpPath : uint8_t {
	SVF_AMP,    ///< The SVF, then the envelope amplifier: SvfStage then AmpStage, bit for bit.
	LPG_FOLLOW, ///< The envelope times the level is the vactrol's target; the vactrol opens the low-pass gate.
	LPG_STRIKE, ///< Note-on pings the vactrol, the gate's output times the level; the envelope is not used.
};
/// The paths a stage's step is made for.
using FilterAmpPaths = dsp::ModeList<FilterAmpPath::SVF_AMP, FilterAmpPath::LPG_FOLLOW, FilterAmpPath::LPG_STRIKE>;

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
/// @details **SVF_AMP** steps `SvfStage`'s filter then `AmpStage`'s `(y·e)·gain`, in their operation order, so it is
/// those two stages bit for bit. **LPG_FOLLOW**: the envelope (the amp program the instrument hands the row: ENV 1's
/// when POOLED, a hold under HOLD, a gate under GATE) times the level is fp::Vactrol LEVEL's target; its state opens
/// fp::LowPassGate on the input. Under HOLD the target is the hold, so the gate sits open and the envelopes act after
/// the pool. **LPG_STRIKE**: the part's start arms fp::Vactrol PING at its first sample; the gate's output times the
/// level; its release does nothing. The vactrol's rates, the gate's colour and the strike's attack come per block.
/// **A Shared change restarts the stage** (the pool rebuilds a stage whose Shared changed): a held part re-attacks, a
/// released one restarts its release, a struck one is struck again. Unlike today's AmpStage, whose empty Shared no
/// edit changes. A released part switched to SVF_AMP or LPG_FOLLOW restarts its release from 0: it is cut over the
/// crossfade block.
/// **Finished** from the state alone, whatever the path: the envelope at rest and the vactrol closed (its level under
/// kSilent, not rising, no strike pending). On SVF_AMP the vactrol never leaves rest, so that is AmpStage's test.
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
		FilterAmpPath path = FilterAmpPath::SVF_AMP; ///< Every part's path.
		Svf::Mode svf = Svf::Mode::LOW_PASS;         ///< The SVF's response on SVF_AMP.
		bool operator==(const Shared&) const = default;
	};
	/// @brief The amp program, which a part takes at its start (as AmpStage's).
	using SettingsT = AmpStage::SettingsT;
	template <class V>
	using CoefficientsT = Envelope::CoefficientsT<V>;
	/// @brief Every path's block values, written by the row every block.
	template <class V>
	struct BlockT {
		V gain{};                    ///< SVF_AMP's gain after the envelope (1 from the rows).
		Svf::CoefficientsT<V> svf{}; ///< SVF_AMP's filter.
		V level{};                   ///< The LPG's level: FOLLOW's target scale, STRIKE's output gain.
		V colour{};                  ///< The gate's colour, 0 to 1.
		V short_decay{};             ///< The vactrol's falling rate (vactrol_rates).
		V decay_tail{};              ///< Its tail (vactrol_rates).
		V attack{};                  ///< STRIKE's rise per sample: MI's 2·f0/fs for the part's note.
		// NOLINTNEXTLINE(readability-identifier-naming): `fields` is the name set_lane requires.
		static constexpr auto fields =
		    std::tuple{&BlockT::gain,        &BlockT::svf,        &BlockT::level, &BlockT::colour,
		               &BlockT::short_decay, &BlockT::decay_tail, &BlockT::attack};
	};
	/// @brief Every path's state; only the path's is stepped.
	template <class V>
	struct StateT {
		Envelope::StateT<V> envelope{}; ///< SVF_AMP's and FOLLOW's envelope.
		Svf::StateT<V> svf{};           ///< SVF_AMP's filter.
		Vactrol::StateT<V> vactrol{};   ///< The LPG paths' vactrol.
		Lpg::StateT<V> lpg{};           ///< The LPG paths' gate.
		// NOLINTNEXTLINE(readability-identifier-naming): `fields` is the name set_lane requires.
		static constexpr auto fields = std::tuple{&StateT::envelope, &StateT::svf, &StateT::vactrol, &StateT::lpg};
	};
	/// @brief The block's prepared values: the vactrol's and the gate's coefficients, the gate's colour ramp, the
	/// level.
	template <class V>
	struct StepT {
		Vactrol::CoefficientsT<V> vactrol{}; ///< The clamped rates and attack.
		Lpg::CoefficientsT<V> lpg{};         ///< The clamped colour.
		Lpg::BlockT<V> lpg_ramp{};           ///< The colour ramp's step.
		V level{};                           ///< The clamped level.
	};

	/// @brief The part's program.
	[[nodiscard]] static CoefficientsT<dsp::f32> coefficients(const Shared& /*shared*/, const SettingsT& settings,
	                                                          const NoteOn& /*on*/) {
		return settings.program;
	}
	/// @brief From rest: SVF_AMP and FOLLOW gate the envelope on, STRIKE arms the vactrol at the part's first sample.
	[[nodiscard]] static StateT<dsp::f32> start(const Shared& shared, const SettingsT& settings, const NoteOn& /*on*/) {
		StateT<dsp::f32> state{};
		if (shared.path == FilterAmpPath::LPG_STRIKE) {
			Vactrol::trigger(state.vactrol, 0);
		}
		else {
			Envelope::gate_on(settings.program, state.envelope);
		}
		return state;
	}
	/// @brief Gated off as AmpStage is, at once for @p at 0, else on sample @p at of the next block, on every path:
	/// STRIKE does not read its envelope, but a part gated on under another path and switched without a restart must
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
		const bool vactrol_closed =
		    state.vactrol.level < kSilent && !(state.vactrol.rising > 0.5F) && !(state.vactrol.countdown >= 0.F);
		return envelope_done && vactrol_closed;
	}

	/// @brief The block's vactrol and gate coefficients, lane by lane through the kernels' own clamps, and the level.
	template <class V>
	[[nodiscard]] static StepT<V> begin(const Shared& shared, const CoefficientsT<V>& coefficients,
	                                    const BlockT<V>& block, StateT<V>& state, std::size_t n) {
		static_cast<void>(dsp::kernel_ops::prepare_block<Envelope>(coefficients, state.envelope, n));
		StepT<V> step{};
		if (shared.path == FilterAmpPath::SVF_AMP) {
			return step;
		}
		const Vactrol::Mode mode =
		    shared.path == FilterAmpPath::LPG_STRIKE ? Vactrol::Mode::PING : Vactrol::Mode::LEVEL;
		for (std::size_t l = 0; l < dsp::fp::kLanesOf<V>; ++l) {
			dsp::place_lane(step.vactrol, l,
			                Vactrol::coefficients({.attack = dsp::fp::lane_of(block.attack, l),
			                                       .short_decay = dsp::fp::lane_of(block.short_decay, l),
			                                       .decay_tail = dsp::fp::lane_of(block.decay_tail, l),
			                                       .mode = mode}));
			dsp::place_lane(step.lpg, l, Lpg::coefficients({.colour = dsp::fp::lane_of(block.colour, l)}));
		}
		step.vactrol.mode = mode;
		step.lpg_ramp = Lpg::prepare(step.lpg, state.lpg, n);
		step.level = dsp::clamp_lanes(dsp::or_if_nan(block.level, 0.F), 0.F, 1.F);
		return step;
	}
	/// @brief The envelope's run: at most @p n samples before any lane's segment changes.
	template <class V>
	[[nodiscard]] static std::size_t run_length(const Shared& /*shared*/, const CoefficientsT<V>& coefficients,
	                                            const StateT<V>& state, std::size_t n) {
		return dsp::kernel_ops::run_length<Envelope>(coefficients, state.envelope, n);
	}
	/// @brief Enters the envelope's run of @p m samples.
	template <class V>
	static void prepare_run(const Shared& /*shared*/, const CoefficientsT<V>& coefficients, StateT<V>& state,
	                        std::size_t m) {
		dsp::kernel_ops::prepare_run<Envelope>(coefficients, state.envelope, m);
	}

	/// @brief One sample on path @p P (with the SVF's response @p M on SVF_AMP).
	template <FilterAmpPath P, Svf::Mode M>
	struct Stepper {
		template <class V>
		[[nodiscard, gnu::always_inline]] static V step(const CoefficientsT<V>& coefficients, const BlockT<V>& block,
		                                                const StepT<V>& prepared, StateT<V>& state, V x) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
			if constexpr (P == FilterAmpPath::SVF_AMP) {
				const V y = Svf::template step<M, V>(block.svf, dsp::EmptyBlock{}, state.svf, x);
				return (y * Envelope::template step<V>(coefficients, dsp::EmptyBlock{}, state.envelope)) * block.gain;
			}
			else if constexpr (P == FilterAmpPath::LPG_FOLLOW) {
				const V e = Envelope::template step<V>(coefficients, dsp::EmptyBlock{}, state.envelope);
				const V s = Vactrol::template step<Vactrol::Mode::LEVEL, V>(prepared.vactrol, dsp::EmptyBlock{},
				                                                            state.vactrol, e * prepared.level);
				return Lpg::template step<V>(prepared.lpg, prepared.lpg_ramp, state.lpg, x, s);
			}
			else {
				const V s = Vactrol::template step<Vactrol::Mode::PING, V>(prepared.vactrol, dsp::EmptyBlock{},
				                                                           state.vactrol, V{0.F});
				return Lpg::template step<V>(prepared.lpg, prepared.lpg_ramp, state.lpg, x, s) * prepared.level;
			}
		}
	};
	/// @brief Calls @p f with the stepper of the sound's path (and response).
	template <class F>
	[[gnu::always_inline]] static void with_stepper(const Shared& shared, const F& f) {
		dsp::with_mode<FilterAmpPaths>(
		    shared.path,
		    // NOLINTNEXTLINE(readability-redundant-lambda-parameter-list): the attribute needs the list
		    [&]<FilterAmpPath P>() __attribute__((always_inline)) {
			    if constexpr (P == FilterAmpPath::SVF_AMP) {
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
};

static_assert(steppable_stage<FilterAmpStage>);

} // namespace deluge::synth::fp
