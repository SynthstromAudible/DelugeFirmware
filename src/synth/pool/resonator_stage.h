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
#include "dsp/core/sample.h"
#include "dsp/float/osc/u32_pack.h"
#include "dsp/float/physical/exciters.h"
#include "dsp/float/physical/fir_string.h"
#include "dsp/float/physical/modal_voice.h"
#include "dsp/float/physical/mode_tables.h"
#include "synth/pool/stage.h"

#include <algorithm>
#include <array>
#include <cassert>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <span>
#include <tuple>

/// @file
/// @brief fp::ResonatorStage: a resonator engine's voice source, an exciter into a resonator, each part lanes-as-time
/// over the line its pool slot owns.
namespace deluge::synth::fp {

/// @brief What strikes or drives the resonator.
enum class ExciterKind : uint8_t {
	Noise,  ///< White noise falling 60 dB over its shape (samples).
	Mallet, ///< A smooth strike its shape (samples) wide.
	Grains, ///< Dust: impulses with its shape the chance a sample.
};

/// @brief What rings.
enum class ResonatorKind : uint8_t {
	String, ///< fp::FirString: a plucked string, its loop FIR only, its line the delay.
	Modal,  ///< fp::ModalVoice: 16 modes voiced from the shape tables (fp::modes), its line the modes' state.
};

/// @brief An exciter into a resonator, per part: a block-only pool stage with a line per part (has_lines).
/// @details Each live lane's part renders alone, lanes as time (four consecutive samples a step), from its scalar state
/// taken out of the bank's lanes and put back once a block; a Poly bank's columns reach its per-sample vectors through
/// a transpose. The kinds are the sound's settings taken at a part's start (its coefficients), so an edit reaches the
/// next notes and a ringing one carries on; the stage keeps nothing in Shared, so the pool's crossfade never restarts
/// it. A released part's loop gain falls by release_damping; it finishes once its output has stayed under kQuietFloor
/// for kQuietBlocks blocks after its release (never before: a held note's sparse exciter can leave a block silent).
struct ResonatorStage {
	using f32 = dsp::f32;
	static constexpr f32 kQuietFloor = 1e-5f;   ///< About −100 dBFS: a released part under it is quiet.
	static constexpr uint32_t kQuietBlocks = 4; ///< Quiet blocks after its release before a part has finished.
	static constexpr std::size_t kColumn = 128; ///< The longest block a Poly bank renders (a pool's kMaxBlock).
	/// The modal voice's accumulator, after a Poly4 bank's columns in the pool's scratch: a vector a sample.
	static constexpr std::size_t kModalScratch = 4 * kColumn;
	static constexpr std::size_t kModalAt = kLineScratchFloats - kModalScratch;

	/// @return A part's line for a resonator kind, in bytes: the FIR string's delay, or the modal voice's state.
	[[nodiscard]] static constexpr std::size_t line_bytes(ResonatorKind kind) {
		if (kind == ResonatorKind::Modal) {
			return (sizeof(dsp::fp::ModalVoiceState) + 31) & ~std::size_t{31};
		}
		return dsp::fp::FirString<true>::kLineFloats * sizeof(f32);
	}

	struct Shared {
		bool operator==(const Shared&) const = default;
	};
	/// @brief The sound's kinds, taken by each part at its start.
	struct SettingsT {
		ExciterKind exciter = ExciterKind::Noise;
		ResonatorKind resonator = ResonatorKind::String;
		bool operator==(const SettingsT&) const = default;
	};
	template <class V>
	using U = dsp::fp::U32Of<V>;

	template <class V>
	struct CoefficientsT {
		V velocity{};     ///< The note's, 0 to 1: the exciter's level.
		U<V> exciter{};   ///< ExciterKind.
		U<V> resonator{}; ///< ResonatorKind.
		// NOLINTNEXTLINE(readability-identifier-naming): `fields` is the name poly_kernel requires.
		static constexpr auto fields =
		    std::tuple{&CoefficientsT::velocity, &CoefficientsT::exciter, &CoefficientsT::resonator};
	};
	template <class V>
	struct BlockT {
		V frequency{};       ///< f0/fs, the part's pitch this block: the string glides to it.
		V decay{};           ///< Samples to fall 60 dB: each part's loop gain comes from it and its own period.
		V brightness{};      ///< 0 (darkest) to 1: the string's damping FIR, the modes' tilt.
		V position{};        ///< 0 to 1: the string's pickup (0 and 1: none), the modes' strike point.
		V structure{};       ///< 0 to 1: the modes' shape (fp::modes::Knobs::structure); the string reads none.
		V character{};       ///< 0 to 1: the modes' material; the string reads none.
		V release_damping{}; ///< Once released, the loop's gain falls by this share, [0, 1].
		V exciter_level{};   ///< The exciter's level (times the velocity).
		V exciter_shape{};   ///< 0 to 1, read by each part's exciter kind (exciter_scale).
		// NOLINTNEXTLINE(readability-identifier-naming)
		static constexpr auto fields =
		    std::tuple{&BlockT::frequency,       &BlockT::decay,         &BlockT::brightness,
		               &BlockT::position,        &BlockT::structure,     &BlockT::character,
		               &BlockT::release_damping, &BlockT::exciter_level, &BlockT::exciter_shape};
	};
	template <class V>
	struct StateT {
		U<V> line{};    ///< The part's slot plus one (Lines::at); 0 in a parked lane.
		U<V> started{}; ///< 0 before the first block: the exciter strikes, the string starts at its pitch.
		V period{};     ///< FirStringState.
		V last_y{};
		V last_o{};
		U<V> write{};
		U<V> filled{};
		V pickup{};
		U<V> noise{}; ///< NoiseBurstState.
		V burst_level{};
		V burst_step{};
		V mallet_level{}; ///< MalletState.
		V mallet_inv_width{};
		V mallet_phase{};
		U<V> mallet_left{};
		U<V> chance{}; ///< ParticlesState.
		U<V> height{};
		U<V> released{}; ///< The part's note is off.
		U<V> quiet{};    ///< Blocks since its release with its output under kQuietFloor.
		// NOLINTNEXTLINE(readability-identifier-naming)
		static constexpr auto fields = std::tuple{&StateT::line,
		                                          &StateT::started,
		                                          &StateT::period,
		                                          &StateT::last_y,
		                                          &StateT::last_o,
		                                          &StateT::write,
		                                          &StateT::filled,
		                                          &StateT::pickup,
		                                          &StateT::noise,
		                                          &StateT::burst_level,
		                                          &StateT::burst_step,
		                                          &StateT::mallet_level,
		                                          &StateT::mallet_inv_width,
		                                          &StateT::mallet_phase,
		                                          &StateT::mallet_left,
		                                          &StateT::chance,
		                                          &StateT::height,
		                                          &StateT::released,
		                                          &StateT::quiet};
	};

	/// @return @p shape (0 to 1) as @p kind reads it: a burst falls 60 dB over 50 to 12,800 samples, a mallet strikes
	/// 4 to 512 samples wide, particles fire with a chance of 1e-4 to 0.1 a sample.
	[[nodiscard]] static f32 exciter_scale(ExciterKind kind, f32 shape) {
		const f32 s = std::clamp(shape, 0.f, 1.f);
		switch (kind) {
		case ExciterKind::Noise:
			return 50.f * std::exp2(8.f * s);
		case ExciterKind::Mallet:
			return 4.f * std::exp2(7.f * s);
		case ExciterKind::Grains:
			break;
		}
		return 1e-4f * std::pow(10.f, 3.f * s);
	}

	static CoefficientsT<f32> coefficients(const Shared& /*shared*/, const SettingsT& settings, const NoteOn& on) {
		return {.velocity = on.velocity,
		        .exciter = static_cast<uint32_t>(settings.exciter),
		        .resonator = static_cast<uint32_t>(settings.resonator)};
	}
	/// @brief A part's start: its slot's line, and noise seeded from its note and unison part (never its slot, so a
	/// part is its solo render wherever it sits).
	static StateT<f32> start(const Shared& /*shared*/, const SettingsT& /*settings*/, const NoteOn& on) {
		const uint32_t seed = (static_cast<uint32_t>(on.note * 16.f) * 2654435761U) ^ (on.unison_part * 40503U);
		return {.line = on.slot + 1,
		        .noise = 22222U ^ seed,
		        .burst_step = 1.f,
		        .mallet_phase = 2.f,
		        .chance = 1U ^ seed,
		        .height = 777U ^ seed};
	}
	static void release(const Shared& /*shared*/, const CoefficientsT<f32>& /*c*/, StateT<f32>& st, uint32_t /*at*/) {
		st.released = 1U; // the damping and the quiet count start with the next block
	}
	[[nodiscard]] static bool finished(const StateT<f32>& st) { return st.released != 0 && st.quiet >= kQuietBlocks; }

	template <class V>
	static void render_block(const Shared& /*shared*/, const CoefficientsT<V>& c, const BlockT<V>& b, StateT<V>& st,
	                         std::span<V> io, const Lines& lines) {
		constexpr std::size_t kN = dsp::fp::kLanesOf<V>;
		const std::size_t n = io.size();
		if constexpr (kN == 1) {
			render_part(c, b, st, 0, io.data(), n, lines);
		}
		else {
			// The pool's own scratch, not a static: pools on other threads (a desktop host's) render at once.
			assert(n <= kColumn && lines.scratch != nullptr);
			static_assert((kN * kColumn) + kModalScratch <= kLineScratchFloats);
			const auto column = [&](std::size_t l) { return lines.scratch + (l * kColumn); };
			for (std::size_t l = 0; l < kN; ++l) {
				render_part(c, b, st, l, column(l), n, lines);
			}
			// Lane l's column holds its samples; the bank's vectors hold a sample's lanes: a transpose of each group.
			std::size_t i = 0;
			for (; i + kN <= n; i += kN) {
				std::array<V, kN> m;
				for (std::size_t r = 0; r < kN; ++r) {
					m[r] = V::load(column(r) + i);
				}
				dsp::transpose(m);
				for (std::size_t t = 0; t < kN; ++t) {
					io[i + t] = m[t];
				}
			}
			for (; i < n; ++i) {
				for (std::size_t l = 0; l < kN; ++l) {
					io[i].set(l, column(l)[i]);
				}
			}
		}
	}

	/// @return The loop gain a pass that falls 60 dB in @p decay samples at @p frequency's period (clamped as the
	/// string clamps it): 10^(−3·P / decay), at most the string's 0.9999 (a top note's longest ring, ~9 s at P = 6).
	[[nodiscard]] static f32 loop_gain(f32 frequency, f32 decay) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		constexpr f32 kLog2Of1000 = 9.965784f; // 3·log2(10)
		const f32 period =
		    std::clamp(1.f / std::max(frequency, 1e-6f), 6.f, static_cast<f32>(dsp::fp::FirString<true>::kLength - 8));
		return std::clamp(std::exp2(-kLog2Of1000 * period / std::max(decay, 1.f)), 0.f, 0.9999f);
	}

private:
	/// Lane @p l's part, alone: its exciter into its resonator over its slot's line, @p n samples into @p out.
	template <class V>
	static void render_part(const CoefficientsT<V>& c, const BlockT<V>& b, StateT<V>& st, std::size_t l, f32* out,
	                        std::size_t n, const Lines& lines) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		using dsp::fp::lane_of;
		using dsp::fp::put_lane;
		std::byte* at = lines.at(lane_of(st.line, l));
		if (at == nullptr) {
			std::fill_n(out, n, 0.f);
			return;
		}
		const bool first = lane_of(st.started, l) == 0;
		const f32 level = lane_of(b.exciter_level, l) * lane_of(c.velocity, l);
		const auto kind = static_cast<ExciterKind>(lane_of(c.exciter, l));
		const f32 shape = exciter_scale(kind, lane_of(b.exciter_shape, l));
		switch (kind) {
		case ExciterKind::Noise: {
			dsp::fp::exciter::NoiseBurstState e{
			    .noise = lane_of(st.noise, l), .level = lane_of(st.burst_level, l), .step = lane_of(st.burst_step, l)};
			dsp::fp::exciter::NoiseBurst<true> exciter{e};
			if (first) {
				exciter.trigger(level, shape);
			}
			exciter.render(out, n);
			put_lane(st.noise, l, e.noise);
			put_lane(st.burst_level, l, e.level);
			put_lane(st.burst_step, l, e.step);
			break;
		}
		case ExciterKind::Mallet: {
			dsp::fp::exciter::MalletState e{.level = lane_of(st.mallet_level, l),
			                                .inv_width = lane_of(st.mallet_inv_width, l),
			                                .phase = lane_of(st.mallet_phase, l),
			                                .left = lane_of(st.mallet_left, l)};
			dsp::fp::exciter::Mallet<true> exciter{e};
			if (first) {
				exciter.trigger(level, shape);
			}
			exciter.render(out, n);
			put_lane(st.mallet_level, l, e.level);
			put_lane(st.mallet_inv_width, l, e.inv_width);
			put_lane(st.mallet_phase, l, e.phase);
			put_lane(st.mallet_left, l, e.left);
			break;
		}
		case ExciterKind::Grains: {
			dsp::fp::exciter::ParticlesState e{.chance = lane_of(st.chance, l), .height = lane_of(st.height, l)};
			dsp::fp::exciter::Particles<true> exciter{e};
			exciter.configure(shape, level);
			exciter.render(out, n);
			put_lane(st.chance, l, e.chance);
			put_lane(st.height, l, e.height);
			break;
		}
		}
		const bool released = lane_of(st.released, l) != 0;
		if (static_cast<ResonatorKind>(lane_of(c.resonator, l)) == ResonatorKind::Modal) {
			render_modal(b, l, first, released, at, out, n, lines);
		}
		else {
			render_string(b, st, l, first, released, at, out, n);
		}
		put_lane(st.started, l, uint32_t{1});
		if (released) {
			f32 peak = 0.f;
			for (std::size_t i = 0; i < n; ++i) {
				peak = std::max(peak, std::fabs(out[i]));
			}
			const uint32_t quiet = lane_of(st.quiet, l);
			put_lane(st.quiet, l, peak < kQuietFloor ? quiet + 1 : 0U);
		}
	}

	/// Lane @p l's string over its line at @p at, @p out (the exciter's) rung in place.
	template <class V>
	static void render_string(const BlockT<V>& b, StateT<V>& st, std::size_t l, bool first, bool released,
	                          std::byte* at, f32* out, std::size_t n) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		using dsp::fp::lane_of;
		using dsp::fp::put_lane;
		using String = dsp::fp::FirString<true>;
		const f32 frequency = lane_of(b.frequency, l);
		dsp::fp::FirStringState s = first ? String::start(frequency)
		                                  : dsp::fp::FirStringState{.period = lane_of(st.period, l),
		                                                            .last_y = lane_of(st.last_y, l),
		                                                            .last_o = lane_of(st.last_o, l),
		                                                            .write = lane_of(st.write, l),
		                                                            .filled = lane_of(st.filled, l),
		                                                            .pickup = lane_of(st.pickup, l)};
		const f32 gain = loop_gain(frequency, lane_of(b.decay, l));
		const f32 feedback = released ? gain * (1.f - lane_of(b.release_damping, l)) : gain;
		auto* line = reinterpret_cast<f32*>(at); // NOLINT(*-reinterpret-cast): the slot's region holds the line
		String string{std::span<f32, String::kLineFloats>{line, String::kLineFloats}, s};
		string.set_tone(feedback, (1.f - std::clamp(lane_of(b.brightness, l), 0.f, 1.f)) * 0.25f); // b: 0.25 darkest
		string.set_pickup(lane_of(b.position, l));
		if (!first) {
			string.glide_to(frequency);
		}
		string.render(out, out, n);
		put_lane(st.period, l, s.period);
		put_lane(st.last_y, l, s.last_y);
		put_lane(st.last_o, l, s.last_o);
		put_lane(st.write, l, s.write);
		put_lane(st.filled, l, s.filled);
		put_lane(st.pickup, l, s.pickup);
	}

	/// Lane @p l's modes, their state in its line at @p at (zeroed at the part's start: a dirty line is silent),
	/// voiced from the block's macros, @p out (the exciter's) rung in place; the accumulator in the pool's scratch.
	template <class V>
	static void render_modal(const BlockT<V>& b, std::size_t l, bool first, bool released, std::byte* at, f32* out,
	                         std::size_t n, const Lines& lines) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		using dsp::fp::lane_of;
		auto* state = reinterpret_cast<dsp::fp::ModalVoiceState*>(at); // NOLINT(*-reinterpret-cast): the line
		if (first) {
			*state = {};
		}
		// Released, every mode's T60 shortens by up to 10×, so a damped release still decays rather than cutting
		const f32 damping = released ? 1.f - (0.9f * std::clamp(lane_of(b.release_damping, l), 0.f, 1.f)) : 1.f;
		const dsp::fp::ModalVoiceSettings settings = dsp::fp::modes::voice({.frequency = lane_of(b.frequency, l),
		                                                                    .structure = lane_of(b.structure, l),
		                                                                    .decay = lane_of(b.decay, l) * damping,
		                                                                    .material = lane_of(b.character, l),
		                                                                    .brightness = lane_of(b.brightness, l),
		                                                                    .position = lane_of(b.position, l)});
		dsp::fp::ModalVoice voice{*state};
		voice.configure(settings, dsp::fp::TermChange::GLIDE); // at once on its first block
		assert(lines.scratch != nullptr && n <= kColumn);
		auto* acc = reinterpret_cast<dsp::Pack<f32, 4>*>(lines.scratch + kModalAt); // NOLINT(*-reinterpret-cast)
		voice.render(out, out, n, acc); // the input is read in full before the output is written
	}
};

static_assert(pool_stage<ResonatorStage> && has_lines<ResonatorStage>);
static_assert(ResonatorStage::line_bytes(ResonatorKind::Modal) <= ResonatorStage::line_bytes(ResonatorKind::String));

} // namespace deluge::synth::fp
