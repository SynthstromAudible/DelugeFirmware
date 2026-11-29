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
#include "dsp/float/filter/svf.h"
#include "dsp/float/osc/blep_oscillator.h"
#include "synth/pool/bank_shapes.h"
#include "synth/pool/stage.h"

#include <cstddef>
#include <span>
#include <tuple>

/// @file
/// @brief The float voice slice's voice as pool stages: a BLEP oscillator, an SVF and an envelope amplifier, each an
/// adapter over its kernel that changes none of its arithmetic.
namespace deluge::synth::fp {

/// @brief The per-note coefficients of a stage whose every coefficient is per block: none.
template <class V>
struct NoCoefficients {
	// NOLINTNEXTLINE(readability-identifier-naming): `fields` is the name set_lane requires.
	static constexpr auto fields = std::tuple<>{};
};

/// @brief dsp::fp::BlepOscillator as a pool stage: its waveform per sound, its increment and duty per block.
struct BlepStage {
	using Kernel = dsp::fp::BlepOscillator; ///< The kernel stepped.
	/// @brief The sound's waveform.
	struct Shared {
		Kernel::Mode mode = Kernel::Mode::SAW; ///< Every part's waveform.
	};
	template <class V>
	using CoefficientsT = NoCoefficients<V>;
	/// @brief The kernel's coefficients, written every block; their `mode` is unused (the sound's is in Shared).
	template <class V>
	using BlockT = Kernel::CoefficientsT<V>;
	template <class V>
	using StateT = Kernel::StateT<V>;

	[[nodiscard]] static CoefficientsT<dsp::f32> coefficients(const Shared& /*shared*/, const NoteOn& /*on*/) {
		return {};
	}
	/// @brief A part starts its cycle at phase 0.
	[[nodiscard]] static StateT<dsp::f32> start(const Shared& /*shared*/, const NoteOn& /*on*/) { return {}; }
	/// @brief A part's block values for @p settings.
	[[nodiscard]] static BlockT<dsp::f32> block(const Kernel::Settings& settings) {
		return Kernel::coefficients(settings);
	}
	/// @brief One block of the waveform into @p io.
	template <class V>
	static void render_block(const Shared& shared, const CoefficientsT<V>& /*coefficients*/, const BlockT<V>& block,
	                         StateT<V>& state, std::span<V> io) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		dsp::with_mode<Kernel::Modes>(shared.mode, [&]<Kernel::Mode M> {
			for (V& y : io) {
				y = Kernel::template step<M, V>(block, dsp::EmptyBlock{}, state);
			}
		});
	}
};

/// @brief dsp::fp::Svf as a pool stage: its response per sound, its gains per block.
struct SvfStage {
	using Kernel = dsp::fp::Svf; ///< The kernel stepped.
	/// @brief The sound's response.
	struct Shared {
		Kernel::Mode mode = Kernel::Mode::LOW_PASS; ///< Every part's response.
	};
	template <class V>
	using CoefficientsT = NoCoefficients<V>;
	/// @brief The kernel's coefficients, written every block; their `mode` is unused (the sound's is in Shared).
	template <class V>
	using BlockT = Kernel::CoefficientsT<V>;
	template <class V>
	using StateT = Kernel::StateT<V>;

	[[nodiscard]] static CoefficientsT<dsp::f32> coefficients(const Shared& /*shared*/, const NoteOn& /*on*/) {
		return {};
	}
	/// @brief A part starts silent.
	[[nodiscard]] static StateT<dsp::f32> start(const Shared& /*shared*/, const NoteOn& /*on*/) { return {}; }
	/// @brief A part's block values for @p settings: its cutoff's tan, once per block.
	[[nodiscard]] static BlockT<dsp::f32> block(const Kernel::Settings& settings) {
		return Kernel::coefficients(settings);
	}
	/// @brief @p io filtered in place.
	template <class V>
	static void render_block(const Shared& shared, const CoefficientsT<V>& /*coefficients*/, const BlockT<V>& block,
	                         StateT<V>& state, std::span<V> io) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		dsp::with_mode<Kernel::Modes>(shared.mode, [&]<Kernel::Mode M> {
			for (V& y : io) {
				y = Kernel::template step<M, V>(block, dsp::EmptyBlock{}, state, y);
			}
		});
	}
};

/// @brief dsp::fp::Envelope into a gain as a pool stage: y = (x · e) · gain, as dsp::fp::Vca computes it.
/// @details The program is the sound's, copied into each part at note on, so a part keeps the program it started
/// with; the gain (velocity folded in by the controls) is per block. The envelope runs through its runs as Poly runs
/// it: split at the least run of the bank's lanes, so a lane is a scalar copy at the bank's split, and a part alone in
/// a Mono bank takes its own runs.
struct AmpStage {
	using Envelope = dsp::fp::Envelope; ///< The kernel stepped.
	/// @brief The sound's program and its steal fade.
	struct Shared {
		Envelope::Coefficients program{}; ///< The program, made safe (Envelope::coefficients).
		dsp::f32 fade_samples = 128.f;    ///< A steal's or cull's fade, in samples: the host's block.
	};
	template <class V>
	using CoefficientsT = Envelope::CoefficientsT<V>;
	/// @brief The level after the envelope.
	template <class V>
	struct BlockT {
		V gain{}; ///< Linear.
		// NOLINTNEXTLINE(readability-identifier-naming): `fields` is the name set_lane requires.
		static constexpr auto fields = std::tuple{&BlockT::gain};
	};
	template <class V>
	using StateT = Envelope::StateT<V>;

	/// @brief The sound's program, for this part to keep.
	[[nodiscard]] static CoefficientsT<dsp::f32> coefficients(const Shared& shared, const NoteOn& /*on*/) {
		return shared.program;
	}
	/// @brief From rest, gated on.
	[[nodiscard]] static StateT<dsp::f32> start(const Shared& shared, const NoteOn& /*on*/) {
		StateT<dsp::f32> state{};
		Envelope::gate_on(shared.program, state);
		return state;
	}
	/// @brief Gated off: into the program's release.
	static void release(const Shared& /*shared*/, const CoefficientsT<dsp::f32>& coefficients,
	                    StateT<dsp::f32>& state) {
		Envelope::gate_off(coefficients, state);
	}
	/// @brief A raised-cosine fade to 0 over the sound's fade length.
	static void fade(const Shared& shared, StateT<dsp::f32>& state) { Envelope::fade(state, shared.fade_samples); }
	/// @brief At rest, with no gap left to close.
	[[nodiscard]] static bool finished(const StateT<dsp::f32>& state) {
		return state.index < 0.f && !(state.gap_left > 0.f);
	}
	/// @brief @p io times the envelope, times the gain.
	template <class V>
	static void render_block(const Shared& /*shared*/, const CoefficientsT<V>& coefficients, const BlockT<V>& block,
	                         StateT<V>& state, std::span<V> io) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		const std::size_t n = io.size();
		const dsp::EmptyBlock b = dsp::kernel_ops::prepare_block<Envelope>(coefficients, state, n);
		std::size_t i = 0;
		while (i < n) {
			const std::size_t m = dsp::kernel_ops::run_length<Envelope>(coefficients, state, n - i);
			dsp::kernel_ops::prepare_run<Envelope>(coefficients, state, m);
			// The loop steps a copy of what the step touches, as Poly's does, so it stays in registers
			StateT<V> looped = dsp::detail::looped(state);
			for (const std::size_t end = i + m; i < end; ++i) {
				io[i] = (io[i] * Envelope::template step<V>(coefficients, b, looped)) * block.gain;
			}
			dsp::detail::copy_stepped(state, looped);
		}
	}
};

/// @brief The float voice slice's voice: a BLEP saw or pulse, an SVF, an envelope amplifier.
using BlepVoiceChain = std::tuple<BlepStage, SvfStage, AmpStage>;

/// @brief The BLEP voice's sound-level settings.
struct BlepVoiceSound {
	dsp::fp::BlepOscillator::Mode oscillator = dsp::fp::BlepOscillator::Mode::SAW; ///< The waveform.
	dsp::fp::Svf::Mode filter = dsp::fp::Svf::Mode::LOW_PASS;                      ///< The response.
	dsp::fp::Envelope::Settings envelope{};                                        ///< The program.
	dsp::f32 fade_samples = 128.f; ///< A steal's or cull's fade: the host's block.
};

/// @brief The pool's Shared for @p sound.
[[nodiscard]] inline std::tuple<BlepStage::Shared, SvfStage::Shared, AmpStage::Shared>
shared_for(const BlepVoiceSound& sound) {
	return {BlepStage::Shared{.mode = sound.oscillator}, SvfStage::Shared{.mode = sound.filter},
	        AmpStage::Shared{.program = dsp::fp::Envelope::coefficients(sound.envelope),
	                         .fade_samples = sound.fade_samples}};
}

/// @brief One part's block values for the BLEP voice: what the matrix gives it each block.
struct BlepVoiceControls {
	dsp::f32 frequency = 0.01f; ///< f0/fs.
	dsp::f32 width = 0.5f;      ///< PULSE duty.
	dsp::f32 cutoff = 0.25f;    ///< fc/fs.
	dsp::f32 q = 0.70710678f;   ///< Q.
	dsp::f32 gain = 1.f;        ///< The level after the envelope, velocity included.
};

/// @brief Writes @p controls into a part's block values: the oscillator's and SVF's coefficients, and the gain.
template <class Blocks>
void write_blocks(const BlepVoiceControls& controls, Blocks& blocks) {
	std::get<0>(blocks) = BlepStage::block({.frequency = controls.frequency, .width = controls.width});
	std::get<1>(blocks) = SvfStage::block({.cutoff = controls.cutoff, .q = controls.q});
	std::get<2>(blocks).gain = controls.gain;
}

/// @brief One bank of the BLEP voice, cycles per sample on the A9 at n = 128: the `float_pool` bench list
/// (`fp_pool_blep_1`, 2 × `fp_pool_blep_2`, 4 × `fp_pool_blep_4`), measured 2026-11-29; docs/dev/a9_dsp_performance.md.
inline constexpr CostTable kBlepVoiceCosts{.mono = 115.58f, .poly2 = 159.90f, .poly4 = 196.00f};

} // namespace deluge::synth::fp
