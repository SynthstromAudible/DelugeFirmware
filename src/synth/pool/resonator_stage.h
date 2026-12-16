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
#include "dsp/float/physical/bowed_string.h"
#include "dsp/float/physical/exciters.h"
#include "dsp/float/physical/fdn.h"
#include "dsp/float/physical/fir_string.h"
#include "dsp/float/physical/modal_resonator.h"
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
	Bow, ///< The Bowed resonator's own bow, its speed rising over its shape (an attack); elsewhere it plays as Noise.
};

/// @brief What rings.
enum class ResonatorKind : uint8_t {
	String, ///< fp::FirString: a plucked string, its loop FIR only, its line the delay.
	Modal,  ///< fp::ModalVoice: 16 modes voiced from the shape tables (fp::modes), its line the modes' state.
	Bowed,  ///< fp::BowedString: a bowed waveguide string, its line the nut and bridge lines.
	Body,   ///< fp::Fdn: a pitched four-line feedback delay network (a box, a tank, a plate), its line the four lines.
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
		if (kind == ResonatorKind::Body) {
			return dsp::fp::Fdn<true>::kLinesFloats * sizeof(f32);
		}
		// String and Bowed take the same: a switch between them keeps the pool, the ringing notes their kind
		return std::max(dsp::fp::FirString<true>::kLineFloats, dsp::fp::BowedString<true>::kLinesFloats) * sizeof(f32);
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
		V frequency{};       ///< f0/fs, the part's pitch this block: the strings glide to it, the modes too.
		V decay{};           ///< Samples to fall 60 dB: the strings' loop or bridge loss, the modes' reference T60.
		V brightness{};      ///< 0 (darkest) to 1: the strings' damping FIR, the modes' tilt.
		V position{};        ///< 0 to 1: String's pickup (0 and 1: none), the modes' strike point, the bow point.
		V structure{};       ///< 0 to 1: the modes' shape (fp::modes::Knobs::structure); the strings read none.
		V character{};       ///< 0 to 1: the modes' material, the bow's pressure; String reads none.
		V release_damping{}; ///< Once released, the loop's gain (or the bridge loss) falls by this share, [0, 1].
		V exciter_level{};   ///< The exciter's level (times the velocity); the Bow's speed.
		V exciter_shape{};   ///< 0 to 1, read by each part's exciter kind (exciter_scale): the Bow's attack.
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
		V bow{};          ///< The bow's envelope, 0 to 1: it rises over the attack while the note is held.
		V bow_velocity{}; ///< BowedStringState: the bow's speed and contact where the last block left them.
		V bow_contact{};
		V body_structure{}; ///< FdnState: the lines' ratios' spread, the mix's rotation and the taps where the last
		V body_cosine{};    ///< block left them.
		V body_sine{};
		V body_in0{};
		V body_in1{};
		V body_in2{};
		V body_in3{};
		V body_out0{};
		V body_out1{};
		V body_out2{};
		V body_out3{};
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
		                                          &StateT::bow,
		                                          &StateT::bow_velocity,
		                                          &StateT::bow_contact,
		                                          &StateT::body_structure,
		                                          &StateT::body_cosine,
		                                          &StateT::body_sine,
		                                          &StateT::body_in0,
		                                          &StateT::body_in1,
		                                          &StateT::body_in2,
		                                          &StateT::body_in3,
		                                          &StateT::body_out0,
		                                          &StateT::body_out1,
		                                          &StateT::body_out2,
		                                          &StateT::body_out3,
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
		case ExciterKind::Bow:
			return 220.5f * std::pow(300.f, s); // samples: 5 ms to 1.5 s at 44.1 kHz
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
	[[nodiscard]] static f32 loop_gain(f32 frequency, f32 decay, f32 shortest = 6.f,
	                                   f32 longest = static_cast<f32>(dsp::fp::FirString<true>::kLength - 8)) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		constexpr f32 kLog2Of1000 = 9.965784f; // 3·log2(10)
		const f32 period = std::clamp(1.f / std::max(frequency, 1e-6f), shortest, longest);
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
		const auto resonator = static_cast<ResonatorKind>(lane_of(c.resonator, l));
		auto kind = static_cast<ExciterKind>(lane_of(c.exciter, l));
		const bool bowing = kind == ExciterKind::Bow && resonator == ResonatorKind::Bowed;
		kind = kind == ExciterKind::Bow && !bowing ? ExciterKind::Noise : kind; // the bow is the Bowed string's own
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
		case ExciterKind::Bow:
			std::fill_n(out, n, 0.f); // the bow acts at the string's junction, not as its input
			break;
		}
		const bool released = lane_of(st.released, l) != 0;
		if (resonator == ResonatorKind::Modal) {
			render_modal(b, l, first, released, at, out, n, lines);
		}
		else if (resonator == ResonatorKind::Body) {
			render_body(b, st, l, first, released, at, out, n);
		}
		else if (resonator == ResonatorKind::Bowed) {
			render_bowed(b, st, l, {.first = first, .released = released, .bowing = bowing}, level, shape, at, out, n);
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

	/// Where a part is in its life, for render_bowed.
	struct PartAt {
		bool first;    ///< Its first block.
		bool released; ///< Its note is off.
		bool bowing;   ///< Played by the Bow: otherwise a strike drives the string, the bow off it.
	};

	/// Lane @p l's bowed string over its two lines at @p at. Bowing, the bow's speed is @p level times its envelope,
	/// which rises over @p attack samples while held; its contact is full while held and falls to 0 over kBowLift
	/// samples once released, so the string then rings out. A strike (@p out, the exciter's) drives it with no bow.
	template <class V>
	static void render_bowed(const BlockT<V>& b, StateT<V>& st, std::size_t l, PartAt part, f32 level, f32 attack,
	                         std::byte* at, f32* out, std::size_t n) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		using dsp::fp::lane_of;
		using dsp::fp::put_lane;
		using Bowed = dsp::fp::BowedString<true>;
		constexpr f32 kBowLift = 882.f; // 20 ms at 44.1 kHz
		// The bow's top speed (STK's): faster, a light bow can't hold the string in stick-slip and it slips to near
		// silence, so a harder-played note would come out quieter
		constexpr f32 kBowSpeed = 0.25f;
		const f32 frequency = lane_of(b.frequency, l);
		dsp::fp::BowedStringState s = part.first ? Bowed::start(frequency)
		                                         : dsp::fp::BowedStringState{.period = lane_of(st.period, l),
		                                                                     .write = lane_of(st.write, l),
		                                                                     .filled = lane_of(st.filled, l),
		                                                                     .velocity = lane_of(st.bow_velocity, l),
		                                                                     .contact = lane_of(st.bow_contact, l)};
		f32 envelope = part.first ? 0.f : lane_of(st.bow, l);
		f32 contact = 0.f;
		if (part.bowing) {
			envelope = part.released ? envelope : std::min(1.f, envelope + (static_cast<f32>(n) / attack));
			contact = part.released ? std::max(0.f, s.contact - (static_cast<f32>(n) / kBowLift)) : 1.f;
		}
		const f32 gain = loop_gain(frequency, lane_of(b.decay, l), Bowed::kShortest, Bowed::kLongest);
		const f32 loss = part.released ? gain * (1.f - lane_of(b.release_damping, l)) : gain;
		auto* lines = reinterpret_cast<f32*>(at); // NOLINT(*-reinterpret-cast): the slot's region holds both lines
		Bowed string{std::span<f32, Bowed::kLinesFloats>{lines, Bowed::kLinesFloats}, s};
		string.set_tone(loss, (1.f - std::clamp(lane_of(b.brightness, l), 0.f, 1.f)) * 0.25f);
		string.set_bow(lane_of(b.position, l), lane_of(b.character, l), kBowSpeed * level * envelope, contact);
		if (!part.first) {
			string.glide_to(frequency);
		}
		string.render(out, out, n); // a group's input is read before its output is written
		put_lane(st.period, l, s.period);
		put_lane(st.write, l, s.write);
		put_lane(st.filled, l, s.filled);
		put_lane(st.bow_velocity, l, s.velocity);
		put_lane(st.bow_contact, l, s.contact);
		put_lane(st.bow, l, envelope);
	}

	/// Lane @p l's body over its four lines at @p at, @p out (the exciter's) rung in place: its period from the
	/// block's pitch, its lines' ratios, mix and taps from structure, character and position (live, glided and ramped),
	/// each line falling 60 dB in the decay (shortened by the release damping once released).
	template <class V>
	static void render_body(const BlockT<V>& b, StateT<V>& st, std::size_t l, bool first, bool released, std::byte* at,
	                        f32* out, std::size_t n) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		using dsp::fp::lane_of;
		using dsp::fp::put_lane;
		using Body = dsp::fp::Fdn<true>;
		const f32 frequency = lane_of(b.frequency, l);
		const f32 structure = lane_of(b.structure, l);
		const f32 character = lane_of(b.character, l);
		const f32 position = lane_of(b.position, l);
		dsp::fp::FdnState s = first ? Body::start(frequency, structure, character, position)
		                            : dsp::fp::FdnState{.period = lane_of(st.period, l),
		                                                .write = lane_of(st.write, l),
		                                                .filled = lane_of(st.filled, l),
		                                                .structure = lane_of(st.body_structure, l),
		                                                .cosine = lane_of(st.body_cosine, l),
		                                                .sine = lane_of(st.body_sine, l),
		                                                .in = {lane_of(st.body_in0, l), lane_of(st.body_in1, l),
		                                                       lane_of(st.body_in2, l), lane_of(st.body_in3, l)},
		                                                .out = {lane_of(st.body_out0, l), lane_of(st.body_out1, l),
		                                                        lane_of(st.body_out2, l), lane_of(st.body_out3, l)}};
		const f32 damping = released ? 1.f - std::clamp(lane_of(b.release_damping, l), 0.f, 0.999f) : 1.f;
		auto* lines = reinterpret_cast<f32*>(at); // NOLINT(*-reinterpret-cast): the slot's region holds the lines
		Body body{std::span<f32, Body::kLinesFloats>{lines, Body::kLinesFloats}, s};
		// The decay shortened as each line's gain falls by the release damping's share: gain^(1/x) for the T60 / x
		body.set_tone(lane_of(b.decay, l) * damping, (1.f - std::clamp(lane_of(b.brightness, l), 0.f, 1.f)) * 0.25f);
		body.set_shape(structure, character, position);
		if (!first) {
			body.glide_to(frequency);
		}
		body.render(out, out, n); // a group's input is read before its output is written
		// Level with String: the four lines' unit-power taps leave a strike under a string's, 2.7 dB at the defaults
		// and 6.2 at structure and character 0 (every line the period, unmixed); 4 sits between, +1.4 and −2.1 dB
		constexpr f32 kBodyLevel = 4.f;
		for (std::size_t i = 0; i < n; ++i) {
			out[i] = out[i] * kBodyLevel;
		}
		put_lane(st.period, l, s.period);
		put_lane(st.write, l, s.write);
		put_lane(st.filled, l, s.filled);
		put_lane(st.body_structure, l, s.structure);
		put_lane(st.body_cosine, l, s.cosine);
		put_lane(st.body_sine, l, s.sine);
		put_lane(st.body_in0, l, s.in[0]);
		put_lane(st.body_in1, l, s.in[1]);
		put_lane(st.body_in2, l, s.in[2]);
		put_lane(st.body_in3, l, s.in[3]);
		put_lane(st.body_out0, l, s.out[0]);
		put_lane(st.body_out1, l, s.out[1]);
		put_lane(st.body_out2, l, s.out[2]);
		put_lane(st.body_out3, l, s.out[3]);
	}
};

static_assert(pool_stage<ResonatorStage> && has_lines<ResonatorStage>);
static_assert(ResonatorStage::line_bytes(ResonatorKind::Modal) <= ResonatorStage::line_bytes(ResonatorKind::String));

} // namespace deluge::synth::fp
