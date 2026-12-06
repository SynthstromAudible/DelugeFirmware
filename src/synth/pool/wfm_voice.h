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
#include "dsp/float/envelope/block_envelope.h"
#include "dsp/float/envelope/envelope.h"
#include "dsp/float/osc/saw_bands.h"
#include "dsp/float/osc/u32_pack.h"
#include "dsp/float/warp/warp_osc.h"
#include "dsp/float/wavetable/read.h"
#include "dsp/float/wavetable/table.h"
#include "synth/pool/bank_shapes.h"
#include "synth/pool/blep_voice.h"
#include "synth/pool/stage.h"
#include "synth/pool/tone.h"
#include "synth/pool/wfm_kernels.h"
#include "synth/pool/wfm_topology.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <new>
#include <span>
#include <tuple>
#include <utility>

/// @file
/// @brief The Wavetable FM engine's voice source as a pool stage: six wavetable (or sine) operators, each heard at its
/// output level and sending at its mod amount into any operator's phase and frame position through the grid. The
/// topology's schedule renders an operator outside a feedback loop op-major over a chunk and a loop's members sample
/// by sample; either way each send reads what the grid's timing rule says (wfm_kernels.h), so the stage is the scalar
/// reference's arithmetic in every lane. Lanes are parts.
namespace deluge::synth::fp {

/// @brief An operator's wave.
enum class WfmShape : uint8_t {
	SINE,      ///< The saw set's last band, rescaled: no table.
	WAVETABLE, ///< A user table, read flat at its frame position.
};

/// @brief An operator's sound-level choices.
struct WfmOpSound {
	bool on = false;                                 ///< It runs.
	WfmShape shape = WfmShape::SINE;                 ///< Its wave.
	bool fixed = false;                              ///< Pitched in Hz, not as a ratio of the note (the row's).
	const dsp::fp::wavetable::View* table = nullptr; ///< WAVETABLE: its table (shared by every part); null is silence.
	bool operator==(const WfmOpSound&) const = default;
};

/// @brief The Wavetable FM voice source's sound-level choices.
struct WfmSound {
	/// The operators: by default the first two on, both sines (classic 2-op FM).
	std::array<WfmOpSound, kWfmOps> ops{WfmOpSound{.on = true}, WfmOpSound{.on = true}};
	CellMask phase_cells = [] {
		CellMask m{};
		m[1][0] = true; // operator 2 into operator 1
		return m;
	}();
	CellMask position_cells{};
	bool dire = false; ///< CPU pressure: render at 1× with the grid kept.
	ToneSound tone{};  ///< The shaper slot's kind and the filter/amp's path.
	bool operator==(const WfmSound&) const = default;
};

/// @brief One operator's block controls over lanes of V (a part per lane): what the row gives it.
template <class V>
struct WfmOpControlsT {
	V frequency{};  ///< Cycles a sample at the output rate.
	V position{};   ///< Frame position, 0 to 1.
	V out{};        ///< Output level, 0 to 1.
	V mod{};        ///< Mod amount, 0 to 1.
	V attack{};     ///< Samples at the output rate.
	V decay{};      ///< Samples.
	V sustain{1.f}; ///< Level, 0 to 1.
	V release{};    ///< Samples.
};

/// @brief A part's block controls for the Wavetable FM source, over lanes of V.
template <class V>
struct WfmPartControlsT {
	std::array<WfmOpControlsT<V>, kWfmOps> op{};
	std::array<std::array<V, kWfmOps>, kWfmOps> phase_depth{};    ///< [from][to], 0 to 1.
	std::array<std::array<V, kWfmOps>, kWfmOps> position_depth{}; ///< [from][to], −1 to 1.
};

/// @brief The Wavetable FM voice source as a pool stage. See the file's description.
struct WfmStage {
#ifdef DELUGE_WFM_CHUNK
	static constexpr std::size_t kChunk = DELUGE_WFM_CHUNK; ///< Output samples per inner render (a probe image's).
#else
	static constexpr std::size_t kChunk = 16; ///< Output samples per inner render.
#endif

	/// @brief The sound's choices, resolved for rendering (wfm_shared_for).
	struct Shared {
		WfmTopology topology{};                                       ///< The grid compiled.
		std::array<WfmShape, kWfmOps> shape{};                        ///< Each operator's wave.
		std::array<const dsp::fp::wavetable::View*, kWfmOps> table{}; ///< Each WAVETABLE operator's table.
		std::array<bool, kWfmOps> fixed{};                            ///< Each operator pitched in Hz (the row's).
		dsp::fp::warp::Rate rate = dsp::fp::warp::Rate::X1;           ///< 2× when any cell is on, unless dire.
		bool operator==(const Shared&) const = default;
	};

	template <class V>
	using CoefficientsT = NoCoefficients<V>;

	/// @brief One operator's block values over V.
	template <class V>
	struct OpBlockT {
		dsp::fp::U32Of<V> inc{uint32_t{0}};        ///< Phase step a render sample.
		dsp::fp::U32Of<V> band_index{uint32_t{0}}; ///< WAVETABLE: the band read.
		dsp::fp::U32Of<V> band{uint32_t{0}};       ///< WAVETABLE: the band's byte offset in the table.
		dsp::fp::U32Of<V> bits{uint32_t{11}};      ///< WAVETABLE: log2 of the band's size.
		V row_bytes{};                             ///< WAVETABLE: the band's row in bytes, as f32.
		V gain{};                                  ///< WAVETABLE: the band's gain.
		V position{};                              ///< Frame position, clamped.
		V out{};                                   ///< Output level.
		V mod{};                                   ///< Mod amount.
		V attack{};                                ///< Envelope times in samples; sustain a level.
		V decay{};
		V sustain{};
		V release{};
		// NOLINTNEXTLINE(readability-identifier-naming): `fields` is the name set_lane requires.
		static constexpr auto fields = std::tuple{
		    &OpBlockT::inc,   &OpBlockT::band_index, &OpBlockT::band,   &OpBlockT::bits, &OpBlockT::row_bytes,
		    &OpBlockT::gain,  &OpBlockT::position,   &OpBlockT::out,    &OpBlockT::mod,  &OpBlockT::attack,
		    &OpBlockT::decay, &OpBlockT::sustain,    &OpBlockT::release};
	};

	/// @brief A part's block values over V.
	template <class V>
	struct BlockT {
		std::array<OpBlockT<V>, kWfmOps> op{};
		std::array<std::array<V, kWfmOps>, kWfmOps> phase_depth{};    ///< [from][to], clamped (not yet squared).
		std::array<std::array<V, kWfmOps>, kWfmOps> position_depth{}; ///< [from][to], clamped.
		// NOLINTNEXTLINE(readability-identifier-naming): `fields` is the name set_lane requires.
		static constexpr auto fields = std::tuple{&BlockT::op, &BlockT::phase_depth, &BlockT::position_depth};
	};

	/// @brief A part's carried state over V. StateT{} is at rest, its envelopes not yet started.
	template <class V>
	struct StateT {
		std::array<dsp::fp::U32Of<V>, kWfmOps> phase{}; ///< Each operator's phase.
		std::array<V, kWfmOps> level{};                 ///< Each operator's last level signal (read · envelope).
		std::array<V, kWfmOps> before{};                ///< The one before it.
		std::array<dsp::fp::EnvBank<V>, kWfmOps> env{}; ///< Each operator's envelope.
		std::array<V, kWfmOps> started{};               ///< Each operator's: 1 once its envelope is gated on.
		V released{}; ///< 1 once the part is released: an operator not yet started stays at rest.
		V release{};  ///< 1 + the next block's sample to release on; 0 for none.
		dsp::fp::warp::DecimatorStateT<V> decimator{}; ///< The 2× → 1× filter.
		// NOLINTNEXTLINE(readability-identifier-naming): `fields` is the name set_lane requires.
		static constexpr auto fields =
		    std::tuple{&StateT::phase,   &StateT::level,    &StateT::before,  &StateT::env,
		               &StateT::started, &StateT::released, &StateT::release, &StateT::decimator};
	};

	/// @brief Each operator's envelope over a block: its level at the block's first render sample and its step a
	/// render sample (wfm::env_at).
	template <class V>
	struct Glide {
		std::array<V, kWfmOps> from{};
		std::array<V, kWfmOps> step{};
	};

	[[nodiscard]] static CoefficientsT<dsp::f32> coefficients(const Shared& /*shared*/, const NoteOn& /*on*/) {
		return {};
	}
	/// @brief At rest; each operator's envelope is gated on by the first block it runs in (which carries its program),
	/// so an operator switched on during a held note starts then, and one switched on after the release stays at rest.
	[[nodiscard]] static StateT<dsp::f32> start(const Shared& /*shared*/, const NoteOn& /*on*/) { return {}; }
	/// @brief Every operator's envelope gated off on sample @p at of the next block (0: its first).
	static void release(const Shared& /*shared*/, const CoefficientsT<dsp::f32>& /*coefficients*/,
	                    StateT<dsp::f32>& state, uint32_t at) {
		state.release = static_cast<dsp::f32>(at) + 1.f;
	}

	/// @brief The band a WAVETABLE operator reads at @p render_frequency cycles a render sample.
	[[nodiscard]] static std::size_t band_for(dsp::f32 render_frequency) {
		return dsp::fp::saw_band_for(render_frequency);
	}

	/// @brief The block values of each lane of V (a part per lane) for @p controls under @p shared: every control
	/// NaN-guarded and clamped; a lane computes what one part's call does, bit for bit.
	template <class V>
	[[nodiscard]] static BlockT<V> block(const Shared& shared, const WfmPartControlsT<V>& controls) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		using dsp::clamp_lanes;
		using dsp::or_if_nan;
		BlockT<V> b;
		const V per_render{1.f / static_cast<dsp::f32>(std::to_underlying(shared.rate))};
		for (std::size_t k = 0; k < kWfmOps; ++k) {
			const WfmOpControlsT<V>& c = controls.op[k];
			OpBlockT<V>& o = b.op[k];
			const V render_frequency = clamp_lanes(or_if_nan(c.frequency, 0.f), 0.f, 0.45f) * per_render;
			o.inc = dsp::fp::increment_of(render_frequency);
			const dsp::fp::wavetable::View* t = shared.table[k];
			if (shared.shape[k] == WfmShape::WAVETABLE && t != nullptr) {
				for (std::size_t l = 0; l < dsp::fp::kLanesOf<V>; ++l) {
					const std::size_t band = band_for(dsp::fp::lane_of(render_frequency, l));
					dsp::fp::put_lane(o.band_index, l, static_cast<uint32_t>(band));
					dsp::fp::put_lane(o.band, l,
					                  static_cast<uint32_t>(2 * dsp::fp::wavetable::band_offset(t->frames, band)));
					dsp::fp::put_lane(o.bits, l, dsp::fp::band_bits(band));
					dsp::fp::put_lane(o.row_bytes, l, static_cast<dsp::f32>(2 * dsp::fp::wavetable::row_samples(band)));
					dsp::fp::put_lane(o.gain, l, t->gain[band]);
				}
			}
			o.position = wfm::clamp_position(c.position);
			o.out = clamp_lanes(or_if_nan(c.out, 0.f), 0.f, 1.f);
			o.mod = clamp_lanes(or_if_nan(c.mod, 0.f), 0.f, 1.f);
			o.attack = clamp_lanes(or_if_nan(c.attack, 0.f), 0.f, 1e9f);
			o.decay = clamp_lanes(or_if_nan(c.decay, 0.f), 0.f, 1e9f);
			o.sustain = clamp_lanes(or_if_nan(c.sustain, 0.f), 0.f, 1.f);
			o.release = clamp_lanes(or_if_nan(c.release, 0.f), 0.f, 1e9f);
			for (std::size_t i = 0; i < kWfmOps; ++i) {
				b.phase_depth[k][i] = clamp_lanes(or_if_nan(controls.phase_depth[k][i], 0.f), 0.f, 1.f);
				b.position_depth[k][i] = clamp_lanes(or_if_nan(controls.position_depth[k][i], 0.f), -1.f, 1.f);
			}
		}
		return b;
	}

	/// @brief Each active operator's envelope over a block of @p n output samples: gated on in a lane not yet started,
	/// released on its pending sample, advanced by @p n along the block's program; its glide across the block's render
	/// samples.
	template <class V>
	static Glide<V> envelopes(const Shared& shared, const BlockT<V>& block, StateT<V>& state, uint32_t n) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		constexpr std::size_t kN = dsp::fp::kLanesOf<V>;
		const auto total = static_cast<dsp::f32>(n * std::to_underlying(shared.rate));
		std::array<int32_t, kN> release_at{};
		std::array<bool, kN> released{};
		for (std::size_t l = 0; l < kN; ++l) {
			const dsp::f32 r = dsp::fp::lane_of(state.release, l);
			release_at[l] = r > 0.f ? static_cast<int32_t>(r - 1.f) : -1;
			released[l] = dsp::fp::lane_of(state.released, l) > 0.f;
		}
		Glide<V> g;
		for (std::size_t k = 0; k < kWfmOps; ++k) {
			if (!shared.topology.active[k]) {
				continue;
			}
			const OpBlockT<V>& o = block.op[k];
			std::array<dsp::fp::Program, kN> programs{};
			for (std::size_t l = 0; l < kN; ++l) {
				programs[l] =
				    dsp::fp::adsr(dsp::fp::lane_of(o.attack, l), dsp::fp::lane_of(o.decay, l),
				                  dsp::fp::lane_of(o.sustain, l), dsp::fp::lane_of(o.release, l), dsp::fp::Curves{});
				if (dsp::fp::lane_of(state.started[k], l) == 0.f && !released[l]) {
					dsp::fp::env_start(programs[l], state.env[k], l);
				}
			}
			state.started[k] = V{1.f};
			g.from[k] = state.env[k].level;
			dsp::fp::env_advance<V>(programs, state.env[k], n, release_at);
			g.step[k] = (state.env[k].level - g.from[k]) * V{1.f / total};
		}
		for (std::size_t l = 0; l < kN; ++l) {
			if (release_at[l] >= 0) {
				dsp::fp::put_lane(state.released, l, 1.f);
			}
		}
		state.release = V{0.f};
		return g;
	}

	/// @brief One block into @p io: the envelopes, then chunks of kChunk.
	template <class V>
	static void render_block(const Shared& shared, const CoefficientsT<V>& /*coefficients*/, const BlockT<V>& block,
	                         StateT<V>& state, std::span<V> io) {
		const Glide<V> glide = envelopes(shared, block, state, static_cast<uint32_t>(io.size()));
		const Held<V> held = held_for(shared, block);
		const std::size_t rate = std::to_underlying(shared.rate);
		for (std::size_t at = 0; at < io.size(); at += kChunk) {
			render_chunk(shared, block, state, glide, held, io.subspan(at, std::min(kChunk, io.size() - at)),
			             at * rate);
		}
	}

private:
	static constexpr std::size_t kRender = 2 * kChunk; ///< A chunk's render samples at 2×.

	/// What a block holds for the reads: each operator's frame at its own position (for one with no position cell),
	/// and its rows in bytes on the core.
	template <class V>
	struct Held {
		std::array<dsp::fp::wavetable::Frame<V>, kWfmOps> frame{};
		std::array<std::array<uint32_t, dsp::fp::kLanesOf<V>>, kWfmOps> rows{};
	};

	/// One lane type's scratch: a chunk's level signals and mix at the render rate.
	template <class V>
	struct Scratch {
		alignas(16) std::array<std::array<V, kRender>, kWfmOps> level{};
		alignas(16) std::array<V, kRender> mix{};
	};
	using WidestScratch = Scratch<dsp::Pack<dsp::f32, 4>>;
	alignas(WidestScratch) static inline constinit std::array<std::byte, sizeof(WidestScratch)> scratch_storage{};
	template <class V>
	[[nodiscard]] static Scratch<V>& scratch() {
		static_assert(sizeof(Scratch<V>) <= sizeof(WidestScratch) && alignof(Scratch<V>) <= alignof(WidestScratch));
		// NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): implicit object creation in a byte array.
		return *std::launder(reinterpret_cast<Scratch<V>*>(scratch_storage.data()));
	}

	template <class V>
	[[nodiscard]] static Held<V> held_for(const Shared& shared, const BlockT<V>& block) {
		Held<V> h;
		for (std::size_t k = 0; k < kWfmOps; ++k) {
			const dsp::fp::wavetable::View* t = shared.table[k];
			if (!shared.topology.active[k] || shared.shape[k] != WfmShape::WAVETABLE || t == nullptr) {
				continue;
			}
			const OpBlockT<V>& o = block.op[k];
			h.frame[k] =
			    dsp::fp::wavetable::frame_at<V>(o.row_bytes, dsp::fp::wavetable::stored_frames(t->frames), o.position);
			for (std::size_t l = 0; l < dsp::fp::kLanesOf<V>; ++l) {
				h.rows[k][l] = static_cast<uint32_t>(dsp::fp::lane_of(o.row_bytes, l));
			}
		}
		return h;
	}

	/// What one chunk's samples read: the block, its holds and glide, the squared phase depths, the levels the chunk
	/// carries in (the last two of the chunk before), and where the chunk starts in the block.
	template <class V>
	struct Chunk {
		const Shared* shared = nullptr;
		const BlockT<V>* block = nullptr;
		const Held<V>* held = nullptr;
		const Glide<V>* glide = nullptr;
		StateT<V>* state = nullptr;
		Scratch<V>* s = nullptr;
		std::array<V, kWfmOps> prev{};  ///< Each operator's level one sample before the chunk.
		std::array<V, kWfmOps> prev2{}; ///< Two samples before.
		std::size_t i0 = 0;             ///< The chunk's first render sample in the block.
	};

	/// How an operator reads its wave, resolved once a chunk.
	enum class Path : uint8_t {
		SINE,   ///< The saw set's last band.
		HELD,   ///< A table at its block's frame.
		MOVING, ///< A table at a frame its position cells move.
		SILENT, ///< A table that has not arrived.
	};
	static constexpr std::size_t kAnyInputs = kWfmOps + 1; ///< run_op's input count read at run time.

	/// Operator @p k 's read path.
	[[nodiscard]] static Path path_of(const Shared& shared, std::size_t k) {
		if (shared.shape[k] == WfmShape::SINE) {
			return Path::SINE;
		}
		if (shared.table[k] == nullptr) {
			return Path::SILENT;
		}
		return shared.topology.moving[k] ? Path::MOVING : Path::HELD;
	}

	/// An op-major operator's inputs in locals: up to kMax, kCount of them (or `count` at run time).
	template <class V, std::size_t kMax>
	struct OpInputs {
		std::size_t count = 0;
		std::array<const V*, kMax> src{};
		std::array<V, kMax> prev{};
		std::array<V, kMax> prev2{};
		std::array<V, kMax> mod{};
		std::array<V, kMax> pd{};
		std::array<V, kMax> pos{};
		std::array<uint8_t, kMax> timing{}; ///< 0 the source's current sample, 1 its last, 2 its last two averaged.
		std::array<bool, kMax> phase_cell{};
		std::array<bool, kMax> position_cell{};

		/// Operator @p k 's @p n inputs in chunk @p c.
		[[gnu::always_inline]] void fill(const Chunk<V>& c, std::size_t k, std::size_t n) {
			count = n;
			for (std::size_t q = 0; q < n; ++q) {
				const WfmInput& w = c.shared->topology.inputs[k][q];
				src[q] = c.s->level[w.from].data();
				prev[q] = c.prev[w.from];
				prev2[q] = c.prev2[w.from];
				mod[q] = c.block->op[w.from].mod;
				pd[q] = wfm::phase_depth(c.block->phase_depth[w.from][k]);
				pos[q] = c.block->position_depth[w.from][k];
				timing[q] = static_cast<uint8_t>(w.self ? 2 : 0) + static_cast<uint8_t>(w.delayed && !w.self ? 1 : 0);
				phase_cell[q] = w.phase;
				position_cell[q] = w.position;
			}
		}
		/// Input @p q 's level signal at chunk sample @p i before the chunk's third (its reads may reach the carry).
		[[nodiscard]] [[gnu::always_inline]] V lead_level(std::size_t q, std::size_t i) const {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
			const V last = i >= 1 ? src[q][i - 1] : prev[q];
			if (timing[q] == 1) {
				return last;
			}
			V before = prev2[q];
			if (i >= 2) {
				before = src[q][i - 2];
			}
			else if (i == 1) {
				before = prev[q];
			}
			return wfm::self_level(last, before);
		}
		/// Input @p q 's level signal at chunk sample @p i; kSteady when @p i ≥ 2.
		template <bool kSteady>
		[[nodiscard]] [[gnu::always_inline]] V level(std::size_t q, std::size_t i) const {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
			if (timing[q] == 0) {
				return src[q][i];
			}
			if constexpr (kSteady) {
				return timing[q] == 1 ? src[q][i - 1] : wfm::self_level(src[q][i - 1], src[q][i - 2]);
			}
			else {
				return lead_level(q, i);
			}
		}
		/// The phase and position modulation at chunk sample @p i, summed by ascending source.
		template <bool kSteady>
		[[gnu::always_inline]] void sum(std::size_t i, V& pm, V& pp) const {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
			for (std::size_t q = 0; q < count; ++q) {
				const V send = level<kSteady>(q, i) * mod[q];
				if (phase_cell[q]) {
					pm = pm + (pd[q] * send);
				}
				if (position_cell[q]) {
					pp = pp + (pos[q] * send);
				}
			}
		}
	};

	/// An op-major operator's read constants in locals.
	template <class V>
	struct OpRead {
		using P = dsp::fp::U32Of<V>;
		static constexpr std::size_t kN = dsp::fp::kLanesOf<V>;
		const std::byte* base = nullptr;
		uint32_t stored = 0;
		P band{uint32_t{0}};
		P bits{uint32_t{11}};
		V row_bytes{};
		V gain{};
		V position{};
		std::array<uint32_t, kN> rows{};
		dsp::fp::wavetable::Frame<V> frame{};

		/// Operator @p k 's, in chunk @p c.
		[[gnu::always_inline]] void fill(const Chunk<V>& c, std::size_t k) {
			const OpBlockT<V>& o = c.block->op[k];
			if (const dsp::fp::wavetable::View* table = c.shared->table[k]; table != nullptr) {
				base = reinterpret_cast<const std::byte*>(table->samples);
				stored = dsp::fp::wavetable::stored_frames(table->frames);
			}
			band = o.band;
			bits = o.bits;
			row_bytes = o.row_bytes;
			gain = o.gain;
			position = o.position;
			rows = c.held->rows[k];
			frame = c.held->frame[k];
		}
		/// The read at @p phase, @p pp the position modulation (a MOVING path's).
		template <Path kPath>
		[[nodiscard]] [[gnu::always_inline]] V read(P phase, V pp) const {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
			if constexpr (kPath == Path::SINE) {
				return wfm::sine_read<V>(phase);
			}
			else if constexpr (kPath == Path::SILENT) {
				return V{0.f};
			}
			else {
				dsp::fp::wavetable::Frame<V> at_frame = frame;
				if constexpr (kPath == Path::MOVING) {
					at_frame = dsp::fp::wavetable::frame_at<V>(row_bytes, stored, wfm::clamp_position(position + pp));
				}
				if constexpr (kN == 4) {
					const P n = phase >> (P{uint32_t{32}} - bits);
					const P at = band + at_frame.row_offset + (n << 1);
					return dsp::fp::wavetable::read_cell_at(base, at, rows, dsp::fp::to_unit(phase << bits),
					                                        at_frame.ty)
					       * gain;
				}
				else {
					P row{};
					for (std::size_t l = 0; l < kN; ++l) {
						dsp::fp::put_lane(row, l, rows[l]);
					}
					return dsp::fp::wavetable::read_cell<V>(base, band, bits, row, at_frame, phase) * gain;
				}
			}
		}
	};

	/// A one-voice operator's samples [@p i, …) four at a time, consecutive samples in the lanes: its inputs are
	/// rendered already (an operator outside any loop reads none of its own), so the samples are independent; lane j's
	/// phase is the phase plus j increments (exact, as the u32 sum wraps), its envelope index fi + j. Each lane's
	/// arithmetic is the one-voice step's. @return the first sample not rendered; @p phase and @p fi moved on.
	template <Path kPath, std::size_t kMax>
	[[nodiscard]] static std::size_t run_lanes(const OpInputs<dsp::f32, kMax>& in, const OpRead<dsp::f32>& rd,
	                                           uint32_t& phase, uint32_t inc, dsp::f32 from, dsp::f32 glide,
	                                           dsp::f32* __restrict out, std::size_t i, std::size_t m, dsp::f32& fi) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		using V4 = dsp::Pack<dsp::f32, 4>;
		using P4 = dsp::fp::U32Pack<4>;
		const P4 steps{dsp::detail::U32Lanes<4>{0U, inc, 2U * inc, 3U * inc}};
		const V4 offsets{dsp::detail::F32Lanes<4>{0.f, 1.f, 2.f, 3.f}};
		OpRead<V4> rd4;
		rd4.base = rd.base;
		rd4.stored = rd.stored;
		rd4.band = P4{rd.band};
		rd4.bits = P4{rd.bits};
		rd4.row_bytes = V4{rd.row_bytes};
		rd4.gain = V4{rd.gain};
		rd4.position = V4{rd.position};
		rd4.rows = {rd.rows[0], rd.rows[0], rd.rows[0], rd.rows[0]};
		rd4.frame = {.row_offset = P4{rd.frame.row_offset}, .ty = V4{rd.frame.ty}};
		for (; i + 4 <= m; i += 4, fi += 4.f) {
			V4 pm{0.f};
			V4 pp{0.f};
			for (std::size_t q = 0; q < in.count; ++q) {
				const V4 send = V4::load(in.src[q] + i - in.timing[q]) * V4{in.mod[q]};
				if (in.phase_cell[q]) {
					pm = pm + (V4{in.pd[q]} * send);
				}
				if (in.position_cell[q]) {
					pp = pp + (V4{in.pos[q]} * send);
				}
			}
			const V4 raw = rd4.template read<kPath>((P4{phase} + steps) + wfm::phase_offset(pm), pp);
			(raw * (V4{from} + (V4{glide} * (V4{fi} + offsets)))).store(out + i);
			phase = phase + (4U * inc);
		}
		return i;
	}

	/// Operator @p k outside any loop, op-major over @p m chunk samples: its constants, phase and inputs in locals
	/// (its path and, up to 2, its input count template arguments), its output through a pointer nothing else in the
	/// loop is reached by. The scalar reference's arithmetic in its order, bit for bit.
	template <class V, Path kPath, std::size_t kInputs>
	static void run_op(Chunk<V>& c, std::size_t k, std::size_t m) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		using P = dsp::fp::U32Of<V>;
		OpInputs<V, kInputs == kAnyInputs ? kWfmOps : kInputs> in;
		in.fill(c, k, kInputs == kAnyInputs ? c.shared->topology.input_count[k] : kInputs);
		OpRead<V> rd;
		rd.fill(c, k);
		P phase = c.state->phase[k];
		const P inc = c.block->op[k].inc;
		const V from = c.glide->from[k];
		const V glide = c.glide->step[k];
		V* __restrict out = c.s->level[k].data();
		const auto sample = [&]<bool kSteady>(std::size_t i, dsp::f32 fi) __attribute__((always_inline)) {
			V pm{0.f};
			V pp{0.f};
			in.template sum<kSteady>(i, pm, pp);
			out[i] = rd.template read<kPath>(phase + wfm::phase_offset(pm), pp) * wfm::env_at(from, glide, fi);
			phase = phase + inc;
		};
		auto fi = static_cast<dsp::f32>(c.i0);
		const std::size_t lead = std::min<std::size_t>(2, m);
		for (std::size_t i = 0; i < lead; ++i, fi += 1.f) {
			sample.template operator()<false>(i, fi);
		}
		std::size_t i = lead;
		if constexpr (std::same_as<V, dsp::f32>) {
			// One voice: four samples a vector (an op-major operator has no self input, so none reads its own output)
			i = run_lanes<kPath>(in, rd, phase, inc, from, glide, out, i, m, fi);
		}
		for (; i < m; ++i, fi += 1.f) {
			sample.template operator()<true>(i, fi);
		}
		c.state->phase[k] = phase;
	}

	/// run_op for operator @p k, its path and input count dispatched once a chunk.
	template <class V, Path kPath>
	static void run_op_for(Chunk<V>& c, std::size_t k, std::size_t m) {
		switch (c.shared->topology.input_count[k]) {
		case 0:
			run_op<V, kPath, 0>(c, k, m);
			break;
		case 1:
			run_op<V, kPath, 1>(c, k, m);
			break;
		case 2:
			run_op<V, kPath, 2>(c, k, m);
			break;
		default:
			run_op<V, kPath, kAnyInputs>(c, k, m);
			break;
		}
	}

	/// Member @p q 's sample @p i of a loop (@p fi its render sample in the block): its inputs, read by its path, its
	/// envelope; its phase stepped.
	template <class V, std::size_t kMembers, bool kSteady>
	[[gnu::always_inline]] static void
	loop_sample(std::array<OpInputs<V, kWfmOps>, kMembers>& in, const std::array<OpRead<V>, kMembers>& rd,
	            std::array<dsp::fp::U32Of<V>, kMembers>& phase, const std::array<dsp::fp::U32Of<V>, kMembers>& inc,
	            const std::array<V, kMembers>& from, const std::array<V, kMembers>& glide,
	            const std::array<V*, kMembers>& out, const std::array<Path, kMembers>& path, std::size_t q,
	            std::size_t i, dsp::f32 fi) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		V pm{0.f};
		V pp{0.f};
		in[q].template sum<kSteady>(i, pm, pp);
		const dsp::fp::U32Of<V> at = phase[q] + wfm::phase_offset(pm);
		V raw{0.f};
		switch (path[q]) {
		case Path::SINE:
			raw = rd[q].template read<Path::SINE>(at, pp);
			break;
		case Path::HELD:
			raw = rd[q].template read<Path::HELD>(at, pp);
			break;
		case Path::MOVING:
			raw = rd[q].template read<Path::MOVING>(at, pp);
			break;
		case Path::SILENT:
			break;
		}
		out[q][i] = raw * wfm::env_at(from[q], glide[q], fi);
		phase[q] = phase[q] + inc[q];
	}

	/// A loop of kMembers operators (@p run), sample by sample in index order over @p m chunk samples: each member's
	/// inputs, read constants, phase and glide in locals.
	template <class V, std::size_t kMembers>
	static void run_loop(Chunk<V>& c, const WfmComponent& run, std::size_t m) {
		using P = dsp::fp::U32Of<V>;
		const WfmTopology& t = c.shared->topology;
		std::array<OpInputs<V, kWfmOps>, kMembers> in;
		std::array<OpRead<V>, kMembers> rd;
		std::array<P, kMembers> phase{};
		std::array<P, kMembers> inc{};
		std::array<V, kMembers> from{};
		std::array<V, kMembers> glide{};
		std::array<V*, kMembers> out{};
		std::array<Path, kMembers> path{};
		for (std::size_t q = 0; q < kMembers; ++q) {
			const std::size_t k = t.order[run.first + q];
			in[q].fill(c, k, t.input_count[k]);
			rd[q].fill(c, k);
			phase[q] = c.state->phase[k];
			inc[q] = c.block->op[k].inc;
			from[q] = c.glide->from[k];
			glide[q] = c.glide->step[k];
			out[q] = c.s->level[k].data();
			path[q] = path_of(*c.shared, k);
		}
		auto fi = static_cast<dsp::f32>(c.i0);
		const std::size_t lead = std::min<std::size_t>(2, m);
		for (std::size_t i = 0; i < lead; ++i, fi += 1.f) {
			for (std::size_t q = 0; q < kMembers; ++q) {
				loop_sample<V, kMembers, false>(in, rd, phase, inc, from, glide, out, path, q, i, fi);
			}
		}
		for (std::size_t i = lead; i < m; ++i, fi += 1.f) {
			for (std::size_t q = 0; q < kMembers; ++q) {
				loop_sample<V, kMembers, true>(in, rd, phase, inc, from, glide, out, path, q, i, fi);
			}
		}
		for (std::size_t q = 0; q < kMembers; ++q) {
			c.state->phase[t.order[run.first + q]] = phase[q];
		}
	}

	/// run_loop for @p run, its member count dispatched once a chunk.
	template <class V>
	static void run_loop_for(Chunk<V>& c, const WfmComponent& run, std::size_t m) {
		switch (run.count) {
		case 1:
			run_loop<V, 1>(c, run, m);
			break;
		case 2:
			run_loop<V, 2>(c, run, m);
			break;
		case 3:
			run_loop<V, 3>(c, run, m);
			break;
		case 4:
			run_loop<V, 4>(c, run, m);
			break;
		case 5:
			run_loop<V, 5>(c, run, m);
			break;
		default:
			run_loop<V, kWfmOps>(c, run, m);
			break;
		}
	}

	/// The schedule's components over @p m chunk samples: a loop's members sample by sample, any other operator
	/// op-major.
	template <class V>
	static void render_components(Chunk<V>& c, std::size_t m) {
		const WfmTopology& t = c.shared->topology;
		for (std::size_t r = 0; r < t.component_count; ++r) {
			const WfmComponent& run = t.components[r];
			if (run.loop) {
				run_loop_for(c, run, m);
				continue;
			}
			const std::size_t k = t.order[run.first];
			switch (path_of(*c.shared, k)) {
			case Path::SINE:
				run_op_for<V, Path::SINE>(c, k, m);
				break;
			case Path::HELD:
				run_op_for<V, Path::HELD>(c, k, m);
				break;
			case Path::MOVING:
				run_op_for<V, Path::MOVING>(c, k, m);
				break;
			case Path::SILENT:
				run_op_for<V, Path::SILENT>(c, k, m);
				break;
			}
		}
	}

	/// The chunk's mix over @p m samples: Σ level · output over the active operators, in index order.
	template <class V>
	static void mix_chunk(const Chunk<V>& c, std::size_t m) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		const WfmTopology& t = c.shared->topology;
		for (std::size_t i = 0; i < m; ++i) {
			V sum{0.f};
			for (std::size_t k = 0; k < kWfmOps; ++k) {
				if (t.active[k]) {
					sum = sum + (c.s->level[k][i] * c.block->op[k].out);
				}
			}
			c.s->mix[i] = sum;
		}
	}

	/// One chunk of @p out (starting @p i0 render samples into the block): the schedule's components, the mix by
	/// operator index, the last two levels carried on, then the decimator at 2×.
	template <class V>
	static void render_chunk(const Shared& shared, const BlockT<V>& block, StateT<V>& state, const Glide<V>& glide,
	                         const Held<V>& held, std::span<V> out, std::size_t i0) {
		const WfmTopology& t = shared.topology;
		const std::size_t m = out.size() * std::to_underlying(shared.rate);
		Chunk<V> c{.shared = &shared,
		           .block = &block,
		           .held = &held,
		           .glide = &glide,
		           .state = &state,
		           .s = &scratch<V>(),
		           .prev = state.level,
		           .prev2 = state.before,
		           .i0 = i0};
		render_components(c, m);
		mix_chunk(c, m);
		for (std::size_t k = 0; k < kWfmOps; ++k) {
			if (t.active[k]) {
				state.level[k] = c.s->level[k][m - 1];
				state.before[k] = m >= 2 ? c.s->level[k][m - 2] : c.prev[k];
			}
		}
		if (shared.rate == dsp::fp::warp::Rate::X2) {
			dsp::fp::warp::decimate(state.decimator, std::span<const V>{c.s->mix}.first(m), out);
		}
		else {
			std::copy_n(c.s->mix.begin(), m, out.begin());
		}
	}
};

/// @brief The pool's Shared for @p sound: the grid's topology under @p schedule, each operator's wave and table, the
/// rate (2× when any cell is on, unless dire).
[[nodiscard]] inline WfmStage::Shared wfm_shared_for(const WfmSound& sound, Schedule schedule = Schedule::SPLIT) {
	WfmStage::Shared shared;
	std::array<bool, kWfmOps> on{};
	for (std::size_t k = 0; k < kWfmOps; ++k) {
		on[k] = sound.ops[k].on;
		shared.shape[k] = sound.ops[k].shape;
		shared.table[k] = sound.ops[k].shape == WfmShape::WAVETABLE ? sound.ops[k].table : nullptr;
		shared.fixed[k] = sound.ops[k].fixed;
	}
	shared.topology = compile_topology(on, sound.phase_cells, sound.position_cells, schedule);
	shared.rate = shared.topology.any_cell && !sound.dire ? dsp::fp::warp::Rate::X2 : dsp::fp::warp::Rate::X1;
	return shared;
}

/// @brief The Wavetable FM voice: the operators, an SVF, an envelope amplifier.
using WfmVoiceChain = std::tuple<WfmStage, SvfStage, AmpStage>;

/// @brief The WFM row's voice: the Wavetable FM stage, the shaper slot, the filter/amp. On NONE and SVF_AMP it renders
/// as WfmVoiceChain does, bit for bit.
using WfmToneChain = std::tuple<WfmStage, ShaperStage, FilterAmpStage>;

/// @brief One bank's fixed part of a Wavetable FM voice at 1× (the pool, the SVF, the amplifier), cycles per sample on
/// the A9 at n = 128: the `wfm` list's pool recipes after the stage's specialised loops, 2026-12-05, nine rounds —
/// `fp_pool_wfm_base_N` (one sine heard) less one held operator (`held2` − `base`) (docs/dev/a9_dsp_performance.md,
/// "The stage's loops, specialised"; the Mono column after samples in lanes, three rounds). Every table here is a
/// bank's.
inline constexpr CostTable kWfmBaseCosts{.mono = 90.12f, .poly2 = 104.78f, .poly4 = 223.12f};
/// @brief The same at 2× (the decimator too): `fm2` less two 2× operators, and at least kWfmBaseCosts (Poly2's and
/// Poly4's differences came under it, within the derivation's error).
inline constexpr CostTable kWfmBase2xCosts{.mono = 138.78f, .poly2 = 104.78f, .poly4 = 223.12f};
/// @brief One operator at 1× holding its frame (no position cell): `held2` − `base` (a wavetable operator).
inline constexpr CostTable kWfmHeldOpCosts{.mono = 72.98f, .poly2 = 135.22f, .poly4 = 186.08f};
/// @brief One operator at 2× holding its frame: `fm3` − `fm2` (a third sine, receiving).
inline constexpr CostTable kWfmOpCosts{.mono = 119.35f, .poly2 = 283.70f, .poly4 = 382.68f};
/// @brief One operator at 2× reading a moving frame (a position cell reaches it): `moving3` − `fm3`, plus the 2×
/// operator it replaced.
inline constexpr CostTable kWfmMovingOpCosts{.mono = 250.80f, .poly2 = 588.28f, .poly4 = 846.68f};

/// @brief The bank costs a pool for @p sound books: the base, and each operator that runs by its class at the rate
/// (a moving one at 1× under dire at half its 2× cost).
[[nodiscard]] inline CostTable wfm_costs_for(const WfmSound& sound) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
	const WfmStage::Shared shared = wfm_shared_for(sound);
	const bool x2 = shared.rate == dsp::fp::warp::Rate::X2;
	CostTable c = x2 ? kWfmBase2xCosts : kWfmBaseCosts;
	const auto add = [&](const CostTable& t, dsp::f32 share) {
		c = {.mono = c.mono + (t.mono * share),
		     .poly2 = c.poly2 + (t.poly2 * share),
		     .poly4 = c.poly4 + (t.poly4 * share)};
	};
	for (std::size_t k = 0; k < kWfmOps; ++k) {
		if (!shared.topology.active[k]) {
			continue;
		}
		if (shared.topology.moving[k]) {
			add(kWfmMovingOpCosts, x2 ? 1.f : 0.5f);
		}
		else {
			add(x2 ? kWfmOpCosts : kWfmHeldOpCosts, 1.f);
		}
	}
	return {.mono = c.mono + tone_costs(sound.tone).mono,
	        .poly2 = c.poly2 + tone_costs(sound.tone).poly2,
	        .poly4 = c.poly4 + tone_costs(sound.tone).poly4};
}

} // namespace deluge::synth::fp
