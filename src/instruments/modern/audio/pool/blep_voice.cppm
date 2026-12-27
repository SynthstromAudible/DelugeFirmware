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
/// @brief The float voice slice's voice as pool stages: a BLEP oscillator, an SVF and an envelope amplifier, each an
/// adapter over its kernel that changes none of its arithmetic.
export module deluge.instruments.modern.audio.pool:blep_voice;

import std.compat;
import deluge.dsp.core;
import deluge.dsp.drivers;
import deluge.dsp.fp.envelope;
import deluge.dsp.fp.filter;
import deluge.dsp.fp.osc;
import deluge.dsp.vector;
import :bank_shapes;
import :stage;

export namespace deluge::instruments::modern::audio::pool {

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
		bool operator==(const Shared&) const = default;
	};
	template <class V>
	using CoefficientsT = NoCoefficients<V>;
	/// @brief The kernel's coefficients, written every block; their `mode` is unused (the sound's is in Shared).
	template <class V>
	using BlockT = Kernel::CoefficientsT<V>;
	template <class V>
	using StateT = Kernel::StateT<V>;

	[[nodiscard]] static constexpr CoefficientsT<dsp::f32> coefficients(const Shared& /*shared*/,
	                                                                    const NoteOn& /*on*/) {
		return {};
	}
	/// @brief A part starts its cycle at phase 0.
	[[nodiscard]] static constexpr StateT<dsp::f32> start(const Shared& /*shared*/, const NoteOn& /*on*/) { return {}; }
	/// @brief A part's block values for @p settings.
	[[nodiscard]] static constexpr BlockT<dsp::f32> block(const Kernel::Settings& settings) {
		return Kernel::coefficients(settings);
	}
	/// @brief Nothing prepared per block.
	template <class V>
	using StepT = NoStep;
	/// @brief Nothing to prepare.
	template <class V>
	[[nodiscard]] static NoStep begin(const Shared& /*shared*/, const CoefficientsT<V>& /*coefficients*/,
	                                  const BlockT<V>& /*block*/, const StateT<V>& /*state*/, std::size_t /*n*/) {
		return {};
	}
	/// @brief No runs: the whole block.
	template <class V>
	[[nodiscard]] static std::size_t run_length(const Shared& /*shared*/, const CoefficientsT<V>& /*coefficients*/,
	                                            const StateT<V>& /*state*/, std::size_t n) {
		return n;
	}
	/// @brief Nothing to enter: one run.
	template <class V>
	static void prepare_run(const Shared& /*shared*/, const CoefficientsT<V>& /*coefficients*/, StateT<V>& /*state*/,
	                        std::size_t /*m*/) {}
	/// @brief One sample of the waveform @p M.
	template <Kernel::Mode M>
	struct Stepper {
		template <class V>
		[[nodiscard, gnu::always_inline]] static V step(const CoefficientsT<V>& /*coefficients*/,
		                                                const BlockT<V>& block, const NoStep& /*prepared*/,
		                                                StateT<V>& state, V /*x*/) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
			return Kernel::template step<M, V>(block, dsp::EmptyBlock{}, state);
		}
	};
	/// @brief Calls @p f with the stepper of the sound's waveform.
	template <class F>
	[[gnu::always_inline]] static void with_stepper(const Shared& shared, const F& f) {
		dsp::with_mode<Kernel::Modes>(
		    shared.mode,
		    // NOLINTNEXTLINE(readability-redundant-lambda-parameter-list): the attribute needs the list
		    [&]<Kernel::Mode M>() __attribute__((always_inline)) { f(Stepper<M>{}); });
	}
	/// @brief One block of the waveform into @p io.
	template <class V>
	static void render_block(const Shared& shared, const CoefficientsT<V>& coefficients, const BlockT<V>& block,
	                         StateT<V>& state, std::span<V> io) {
		with_stepper(shared, [&]<class St>(const St& /*stepper*/) {
			for (V& y : io) {
				y = St::template step<V>(coefficients, block, NoStep{}, state, y);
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
		bool operator==(const Shared&) const = default;
	};
	template <class V>
	using CoefficientsT = NoCoefficients<V>;
	/// @brief The kernel's coefficients, written every block; their `mode` is unused (the sound's is in Shared).
	template <class V>
	using BlockT = Kernel::CoefficientsT<V>;
	template <class V>
	using StateT = Kernel::StateT<V>;

	[[nodiscard]] static constexpr CoefficientsT<dsp::f32> coefficients(const Shared& /*shared*/,
	                                                                    const NoteOn& /*on*/) {
		return {};
	}
	/// @brief A part starts silent.
	[[nodiscard]] static constexpr StateT<dsp::f32> start(const Shared& /*shared*/, const NoteOn& /*on*/) { return {}; }
	/// @brief The block values of each lane of V (a part per lane) for @p settings: its cutoff's tan, once per block.
	template <class V>
	[[nodiscard]] static constexpr BlockT<V> block(const Kernel::SettingsT<V>& settings) {
		return Kernel::coefficients(settings);
	}
	/// @brief One part's block values (a braced Settings needs no lane type).
	[[nodiscard]] static constexpr BlockT<dsp::f32> block(const Kernel::Settings& settings) {
		return block<dsp::f32>(settings);
	}
	/// @brief Nothing prepared per block.
	template <class V>
	using StepT = NoStep;
	/// @brief Nothing to prepare.
	template <class V>
	[[nodiscard]] static NoStep begin(const Shared& /*shared*/, const CoefficientsT<V>& /*coefficients*/,
	                                  const BlockT<V>& /*block*/, const StateT<V>& /*state*/, std::size_t /*n*/) {
		return {};
	}
	/// @brief No runs: the whole block.
	template <class V>
	[[nodiscard]] static std::size_t run_length(const Shared& /*shared*/, const CoefficientsT<V>& /*coefficients*/,
	                                            const StateT<V>& /*state*/, std::size_t n) {
		return n;
	}
	/// @brief Nothing to enter: one run.
	template <class V>
	static void prepare_run(const Shared& /*shared*/, const CoefficientsT<V>& /*coefficients*/, StateT<V>& /*state*/,
	                        std::size_t /*m*/) {}
	/// @brief One sample filtered by response @p M.
	template <Kernel::Mode M>
	struct Stepper {
		template <class V>
		[[nodiscard, gnu::always_inline]] static V step(const CoefficientsT<V>& /*coefficients*/,
		                                                const BlockT<V>& block, const NoStep& /*prepared*/,
		                                                StateT<V>& state, V x) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
			return Kernel::template step<M, V>(block, dsp::EmptyBlock{}, state, x);
		}
		/// @brief The filter's look-ahead form for the block (look_ahead_stepper).
		using LookT = Kernel::LookAhead;
		[[nodiscard]] static constexpr LookT look(const CoefficientsT<dsp::f32>& /*coefficients*/,
		                                          const BlockT<dsp::f32>& block, const NoStep& /*prepared*/) {
			return Kernel::template look_ahead<M>(block);
		}
		/// @brief No runs.
		static constexpr void look_run(LookT& /*look*/, const CoefficientsT<dsp::f32>& /*coefficients*/,
		                               const StateT<dsp::f32>& /*state*/) {}
		/// @brief Four samples filtered by response @p M, in closed form.
		[[nodiscard, gnu::always_inline]] static dsp::Pack<dsp::f32, 4> constexpr step4(
		    const LookT& look, const CoefficientsT<dsp::f32>& /*coefficients*/, const BlockT<dsp::f32>& /*block*/,
		    const NoStep& /*prepared*/, StateT<dsp::f32>& state, dsp::Pack<dsp::f32, 4> x) {
			return Kernel::step4(look, state, x);
		}
	};
	/// @brief Calls @p f with the stepper of the sound's response.
	template <class F>
	[[gnu::always_inline]] static void with_stepper(const Shared& shared, const F& f) {
		dsp::with_mode<Kernel::Modes>(
		    shared.mode,
		    // NOLINTNEXTLINE(readability-redundant-lambda-parameter-list): the attribute needs the list
		    [&]<Kernel::Mode M>() __attribute__((always_inline)) { f(Stepper<M>{}); });
	}
	/// @brief @p io filtered in place.
	template <class V>
	static void render_block(const Shared& shared, const CoefficientsT<V>& coefficients, const BlockT<V>& block,
	                         StateT<V>& state, std::span<V> io) {
		with_stepper(shared, [&]<class St>(const St& /*stepper*/) {
			for (V& y : io) {
				y = St::template step<V>(coefficients, block, NoStep{}, state, y);
			}
		});
	}
};

/// @brief dsp::fp::Envelope into a gain as a pool stage: y = (x · e) · gain, as dsp::fp::Vca computes it.
/// @details The program is the sound's settings, copied into each part at note on, so a part keeps the program it
/// started with; the gain (velocity folded in by the controls) is per block. The envelope runs through its runs as Poly
/// runs it: split at the least run of the bank's lanes, so a lane is a scalar copy at the bank's split, and a part
/// alone in a Mono bank takes its own runs.
struct AmpStage {
	using Envelope = dsp::fp::Envelope; ///< The kernel stepped.
	/// @brief No code-path choice: one envelope.
	struct Shared {
		bool operator==(const Shared&) const = default;
	};
	/// @brief The sound's program, which a part takes at its start.
	struct SettingsT {
		Envelope::Coefficients program{}; ///< The program, made safe (Envelope::coefficients).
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
	[[nodiscard]] static constexpr CoefficientsT<dsp::f32>
	coefficients(const Shared& /*shared*/, const SettingsT& settings, const NoteOn& /*on*/) {
		return settings.program;
	}
	/// @brief From rest, gated on.
	[[nodiscard]] static constexpr StateT<dsp::f32> start(const Shared& /*shared*/, const SettingsT& settings,
	                                                      const NoteOn& /*on*/) {
		StateT<dsp::f32> state{};
		Envelope::gate_on(settings.program, state);
		return state;
	}
	/// @brief Gated off: into the program's release, at once for @p at 0, else on sample @p at of the next block.
	static constexpr void release(const Shared& /*shared*/, const CoefficientsT<dsp::f32>& coefficients,
	                              StateT<dsp::f32>& state, uint32_t at) {
		if (at == 0) {
			Envelope::gate_off(coefficients, state);
		}
		else {
			Envelope::gate_off_at(coefficients, state, at);
		}
	}
	/// @brief At rest, with no gap left to close.
	[[nodiscard]] static constexpr bool finished(const StateT<dsp::f32>& state) {
		return state.index < 0.f && !(state.gap_left > 0.f);
	}
	/// @brief The envelope's block values.
	template <class V>
	using StepT = dsp::EmptyBlock;
	/// @brief The envelope's block, prepared for @p n samples.
	template <class V>
	[[nodiscard]] static dsp::EmptyBlock begin(const Shared& /*shared*/, const CoefficientsT<V>& coefficients,
	                                           const BlockT<V>& /*block*/, StateT<V>& state, std::size_t n) {
		return dsp::kernel_ops::prepare_block<Envelope>(coefficients, state, n);
	}
	/// @brief The envelope's run: at most @p n samples before any lane's segment changes.
	template <class V>
	[[nodiscard]] static std::size_t run_length(const Shared& /*shared*/, const CoefficientsT<V>& coefficients,
	                                            const StateT<V>& state, std::size_t n) {
		return dsp::kernel_ops::run_length<Envelope>(coefficients, state, n);
	}
	/// @brief Enters the envelope's run of @p m samples.
	template <class V>
	static void prepare_run(const Shared& /*shared*/, const CoefficientsT<V>& coefficients, StateT<V>& state,
	                        std::size_t m) {
		dsp::kernel_ops::prepare_run<Envelope>(coefficients, state, m);
	}
	/// @brief One sample times the envelope, times the gain.
	struct Stepper {
		template <class V>
		[[nodiscard, gnu::always_inline]] static V step(const CoefficientsT<V>& coefficients, const BlockT<V>& block,
		                                                const dsp::EmptyBlock& prepared, StateT<V>& state, V x) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
			return (x * Envelope::template step<V>(coefficients, prepared, state)) * block.gain;
		}
		/// @brief The envelope's look-ahead form for its run (look_ahead_stepper): set by look_run.
		using LookT = Envelope::LookAhead;
		[[nodiscard]] static constexpr LookT look(const CoefficientsT<dsp::f32>& /*coefficients*/,
		                                          const BlockT<dsp::f32>& /*block*/,
		                                          const dsp::EmptyBlock& /*prepared*/) {
			return {};
		}
		/// @brief The run's map, after its prepare_run.
		static constexpr void look_run(LookT& look, const CoefficientsT<dsp::f32>& /*coefficients*/,
		                               const StateT<dsp::f32>& state) {
			look = Envelope::look_ahead(state);
		}
		/// @brief Four samples times the envelope, times the gain, the envelope in closed form.
		[[nodiscard, gnu::always_inline]] static dsp::Pack<dsp::f32, 4> constexpr step4(
		    const LookT& look, const CoefficientsT<dsp::f32>& /*coefficients*/, const BlockT<dsp::f32>& block,
		    const dsp::EmptyBlock& /*prepared*/, StateT<dsp::f32>& state, dsp::Pack<dsp::f32, 4> x) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
			using P = dsp::Pack<dsp::f32, 4>;
			return (x * Envelope::step4(look, state)) * P{block.gain};
		}
	};
	/// @brief Calls @p f with the stepper.
	template <class F>
	[[gnu::always_inline]] static void with_stepper(const Shared& /*shared*/, const F& f) {
		f(Stepper{});
	}
	/// @brief @p io times the envelope, times the gain: begin, then the runs, each stepping a loop copy of what the
	/// step touches (as Poly does, so it stays in registers).
	template <class V>
	static void render_block(const Shared& shared, const CoefficientsT<V>& coefficients, const BlockT<V>& block,
	                         StateT<V>& state, std::span<V> io) {
		const std::size_t n = io.size();
		const dsp::EmptyBlock b = begin(shared, coefficients, block, state, n);
		std::size_t i = 0;
		while (i < n) {
			const std::size_t m = run_length(shared, coefficients, state, n - i);
			prepare_run(shared, coefficients, state, m);
			StateT<V> looped = dsp::looped_state(state);
			for (const std::size_t end = i + m; i < end; ++i) {
				io[i] = Stepper::step<V>(coefficients, block, b, looped, io[i]);
			}
			dsp::copy_stepped(state, looped);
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
};

/// @brief The pool's Shared for @p sound: its waveform and response.
[[nodiscard]] inline std::tuple<BlepStage::Shared, SvfStage::Shared, AmpStage::Shared>
shared_for(const BlepVoiceSound& sound) {
	return {BlepStage::Shared{.mode = sound.oscillator}, SvfStage::Shared{.mode = sound.filter}, AmpStage::Shared{}};
}
/// @brief The pool's settings for @p sound: its envelope program.
[[nodiscard]] inline std::tuple<NoSettings, NoSettings, AmpStage::SettingsT> settings_for(const BlepVoiceSound& sound) {
	return {NoSettings{}, NoSettings{},
	        AmpStage::SettingsT{.program = dsp::fp::Envelope::coefficients(sound.envelope)}};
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
/// (`fp_pool_blep_1`, 2 × `fp_pool_blep_2`, 4 × `fp_pool_blep_4`), the bank fused, measured 2026-12-02;
/// docs/dev/a9_dsp_performance.md, "The fused bank render".
inline constexpr CostTable kBlepVoiceCosts{.mono = 89.06f, .poly2 = 105.26f, .poly4 = 193.44f};

} // namespace deluge::instruments::modern::audio::pool
