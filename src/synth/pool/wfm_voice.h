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

	/// Operator @p k 's read at @p phase and frame position @p y (a held operator's frame resolved once a block).
	template <class V>
	[[nodiscard]] [[gnu::always_inline]] static V read(const Shared& shared, const BlockT<V>& block,
	                                                   const Held<V>& held, std::size_t k, dsp::fp::U32Of<V> phase,
	                                                   V y) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		using P = dsp::fp::U32Of<V>;
		if (shared.shape[k] == WfmShape::SINE) {
			return wfm::sine_read<V>(phase);
		}
		const dsp::fp::wavetable::View* t = shared.table[k];
		if (t == nullptr) {
			return V{0.f};
		}
		const OpBlockT<V>& o = block.op[k];
		const auto* base = reinterpret_cast<const std::byte*>(t->samples);
		const dsp::fp::wavetable::Frame<V> frame =
		    shared.topology.moving[k]
		        ? dsp::fp::wavetable::frame_at<V>(o.row_bytes, dsp::fp::wavetable::stored_frames(t->frames), y)
		        : held.frame[k];
		if constexpr (dsp::fp::kLanesOf<V> == 4) {
			const P n = phase >> (P{uint32_t{32}} - o.bits);
			const P at = o.band + frame.row_offset + (n << 1);
			return dsp::fp::wavetable::read_cell_at(base, at, held.rows[k], dsp::fp::to_unit(phase << o.bits), frame.ty)
			       * o.gain;
		}
		else {
			P row{};
			for (std::size_t l = 0; l < dsp::fp::kLanesOf<V>; ++l) {
				dsp::fp::put_lane(row, l, held.rows[k][l]);
			}
			return dsp::fp::wavetable::read_cell<V>(base, o.band, o.bits, row, frame, phase) * o.gain;
		}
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
		std::array<V, kWfmOps * kWfmOps> pd{}; ///< [from · kWfmOps + to]: wfm::phase_depth of the block's depth.
		std::array<V, kWfmOps> prev{};         ///< Each operator's level one sample before the chunk.
		std::array<V, kWfmOps> prev2{};        ///< Two samples before.
		std::size_t i0 = 0;                    ///< The chunk's first render sample in the block.

		/// Operator @p j 's level @p by samples before chunk sample @p i (1 or 2).
		[[nodiscard]] [[gnu::always_inline]] V back(std::size_t j, std::size_t i, std::size_t by) const {
			if (i >= by) {
				return s->level[j][i - by];
			}
			return i + 1 == by ? prev[j] : prev2[j];
		}
		/// The level signal input @p in sends at chunk sample @p i, by the grid's timing.
		[[nodiscard]] [[gnu::always_inline]] V level_of(const WfmInput& in, std::size_t i) const {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
			if (in.self) {
				return wfm::self_level(back(in.from, i, 1), back(in.from, i, 2));
			}
			return in.delayed ? back(in.from, i, 1) : s->level[in.from][i];
		}
	};

	/// Operator @p k 's level signal at chunk sample @p i: its inputs summed by ascending source, its read, its
	/// envelope.
	template <class V>
	[[gnu::always_inline]] static void render_sample(Chunk<V>& c, std::size_t k, std::size_t i) {
#pragma clang fp contract(off) reassociate(off) reciprocal(off)
		const WfmTopology& t = c.shared->topology;
		V pm{0.f};
		V pp{0.f};
		for (std::size_t q = 0; q < t.input_count[k]; ++q) {
			const WfmInput& in = t.inputs[k][q];
			const V send = c.level_of(in, i) * c.block->op[in.from].mod;
			if (in.phase) {
				pm = pm + (c.pd[(in.from * kWfmOps) + k] * send);
			}
			if (in.position) {
				pp = pp + (c.block->position_depth[in.from][k] * send);
			}
		}
		const V y = wfm::clamp_position(c.block->op[k].position + pp);
		const V raw = read(*c.shared, *c.block, *c.held, k, c.state->phase[k] + wfm::phase_offset(pm), y);
		c.s->level[k][i] = raw * wfm::env_at(c.glide->from[k], c.glide->step[k], static_cast<dsp::f32>(c.i0 + i));
		c.state->phase[k] = c.state->phase[k] + c.block->op[k].inc;
	}

	/// The schedule's components over @p m chunk samples: a loop's members sample by sample, any other operator
	/// op-major.
	template <class V>
	static void render_components(Chunk<V>& c, std::size_t m) {
		const WfmTopology& t = c.shared->topology;
		for (std::size_t r = 0; r < t.component_count; ++r) {
			const WfmComponent& run = t.components[r];
			if (run.loop) {
				for (std::size_t i = 0; i < m; ++i) {
					for (std::size_t q = 0; q < run.count; ++q) {
						render_sample(c, t.order[run.first + q], i);
					}
				}
				continue;
			}
			const std::size_t k = t.order[run.first];
			for (std::size_t i = 0; i < m; ++i) {
				render_sample(c, k, i);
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
		for (std::size_t k = 0; k < kWfmOps; ++k) {
			for (std::size_t q = 0; q < t.input_count[k]; ++q) {
				const std::size_t j = t.inputs[k][q].from;
				c.pd[(j * kWfmOps) + k] = wfm::phase_depth(block.phase_depth[j][k]);
			}
		}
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

/// @brief One bank's fixed part of a Wavetable FM voice at 1× (the pool, the SVF, the amplifier), cycles per sample on
/// the A9 at n = 128: the `wfm` list's pool recipes, 2026-12-04 — `fp_pool_wfm_base_N` (one sine heard) less one held
/// operator (`held2` − `base`) (docs/dev/a9_dsp_performance.md, "The pool's costs"). Every table here is a bank's.
inline constexpr CostTable kWfmBaseCosts{.mono = 72.80f, .poly2 = 93.90f, .poly4 = 257.48f};
/// @brief The same at 2× (the decimator too): `fm2` less two 2× operators, and at least kWfmBaseCosts (Poly4's
/// difference came 3 % under it, within the derivation's error).
inline constexpr CostTable kWfmBase2xCosts{.mono = 128.22f, .poly2 = 115.96f, .poly4 = 257.48f};
/// @brief One operator at 1× holding its frame (no position cell): `held2` − `base` (a wavetable operator).
inline constexpr CostTable kWfmHeldOpCosts{.mono = 212.41f, .poly2 = 276.48f, .poly4 = 315.92f};
/// @brief One operator at 2× holding its frame: `fm3` − `fm2` (a third sine, receiving).
inline constexpr CostTable kWfmOpCosts{.mono = 381.89f, .poly2 = 488.20f, .poly4 = 606.52f};
/// @brief One operator at 2× reading a moving frame (a position cell reaches it): `moving3` − `fm3`, plus the 2×
/// operator it replaced.
inline constexpr CostTable kWfmMovingOpCosts{.mono = 632.93f, .poly2 = 940.88f, .poly4 = 1098.64f};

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
	return c;
}

} // namespace deluge::synth::fp
