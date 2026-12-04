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

#include "dsp/float/envelope/block_envelope.h"
#include "instruments/float/engine_row.h"
#include "instruments/float/matrix.h"
#include "instruments/float/notes.h"
#include "instruments/float/state.h"
#include "plugin/instrument.h"
#include "synth/matrix_float/evaluator.h"
#include "synth/matrix_float/lfo.h"
#include "synth/pool/voice_pool.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <new>
#include <span>
#include <type_traits>
#include <variant>

/// @file
/// @brief A generation of the float instrument: a state with what it holds (its layers' pools and leases), built on
/// the interaction tier, played on the audio tier, retired after the block that replaced it, freed on the
/// interaction tier.
namespace deluge::instruments::fp {

/// @brief The params' values the audio tier reads.
struct LayerValues {
	std::array<std::array<float, kMaxRowParams>, kMaxLayers> row{};    ///< Each layer's row params, by id.
	std::array<std::array<float, kLayerParamCount>, kMaxLayers> own{}; ///< Each layer's own (kLayerParams' order).
	/// The host's modulation of each (ParamMod's amount, in plain units), added to the value as a knob moved.
	std::array<std::array<float, kMaxRowParams>, kMaxLayers> row_mod{};
	std::array<std::array<float, kLayerParamCount>, kMaxLayers> own_mod{};
};

/// @brief What a part's amp stage runs: ENV 1's program (its cable the pool's, at depth 1), a hold at 1 that ignores
/// its gate-off (block-rate envelopes on the gain end the part), or a gate that ends a block after its note. The hold
/// and the gate number their stages as an ADSR does (0 to 2 held, 3 the release), so a part moves between them, and to
/// ENV 1's, from the stage it is in.
enum class AmpMode : uint8_t { NONE, POOLED, HOLD, GATE };

/// @brief One pool slot's modulation: its part's modulated values (by matrix destination), its part LFOs and its
/// part envelopes, and the amp program its pool lane was handed.
struct SlotMod {
	std::array<float, mf::kMaxDestinations> values{};
	mf::LfoBank<dsp::Pack<float, 4>> lfos{}; ///< Its four part LFOs, one per lane.
	std::array<mf::LfoSettings, 4> lfo_kinds{};
	std::array<bool, 4> lfo_started{};
	dsp::fp::EnvBank<dsp::Pack<float, 4>> envs{}; ///< Its four part envelopes, one per lane.
	std::array<bool, 4> env_started{};
	AmpMode amp_mode = AmpMode::NONE;  ///< The program its pool lane runs.
	std::array<float, 5> amp_params{}; ///< ENV 1's params and settings that program was built from (POOLED).
	mf::EnvSettings amp_kind{};
	float amp_depth = 0.f; ///< The pool's ENV 1 cable's depth this block (0: none).
	uint32_t voice = 0;    ///< The part it belongs to: its voice and unison part.
	uint32_t unison = 0;
	bool started = false; ///< A part has taken the slot since the pool was made.
};

/// @brief A layer's LFOs and envelopes, kept with its pool (in the pool's allocation) so a new state that keeps the
/// pool keeps them running: each LFO with the kind it was started as, the restarts so far (each restart draws anew),
/// and the envelopes' params as the last pass left them.
struct LayerMod {
	mf::LfoBank<dsp::Pack<float, 4>> lfos{}; ///< Its four layer LFOs, one per lane.
	std::array<mf::LfoSettings, 4> kinds{};
	std::array<bool, 4> started{};
	uint32_t restarts = 0;
	dsp::fp::EnvBank<dsp::Pack<float, 4>> envs{}; ///< Its four layer envelopes, one per lane.
	std::array<bool, 4> env_started{};
	std::array<float, 20> env_values{}; ///< Each envelope's five params, from the last layer pass.
	bool env_values_known = false;
	std::size_t held = 0; ///< Parts held at the last block: a layer envelope releases when they all go.
};

/// @brief Where a generation is in its life.
enum class Phase : uint8_t {
	FREE,    ///< Holds nothing.
	BUILT,   ///< Built and handed over; not yet taken.
	CURRENT, ///< Playing.
	FADING,  ///< Replaced at this block's edge: renders it faded.
	RETIRED, ///< Done: the interaction tier frees it.
};

/// @brief What a cull reads of one voice: its first part's.
struct VoiceFacts {
	uint32_t voice = 0;    ///< The pool's id for it.
	uint32_t order = 0;    ///< When its note started (the host's voice clock).
	bool released = false; ///< Its note is off.
	bool leaving = false;  ///< Stolen, culled or choked: fading out.
};

/// @brief A row's pool in a layer, with the Shared it was last given.
template <class R>
struct RowPool {
	using Row = R;
	using Pool = synth::fp::VoicePool<typename R::Chain>;
	static_assert(std::same_as<typename R::Blocks, typename Pool::Blocks>);
	static_assert(std::same_as<typename R::Shared, typename Pool::Shared>);
	static_assert(std::same_as<typename R::Settings, typename Pool::Settings>);
	Pool* pool = nullptr;
	R::Shared shared{};
};

/// @brief Calls `f.template operator()<R>()` for the row at @p index of Rows.
template <class... Rows, class F>
void with_row(std::size_t index, const F& f) {
	std::size_t i = 0;
	std::ignore = ((i++ == index ? (f.template operator()<Rows>(), true) : false) || ...);
}

/// @brief One layer's pool in a generation.
template <class... Rows>
struct LayerRun {
	std::variant<std::monostate, RowPool<Rows>...> pool{};
	/// The pool's allocation. The generation that plays the pool last frees it: one whose layer is handed on does not.
	void* memory = nullptr;
	uint8_t polyphony = 0;  ///< The pool's polyphony.
	bool handed_on = false; ///< A newer generation plays this pool: this one must not fade or free it.
	bool inherited = false; ///< The pool came from the generation this one was built from (its `source`).
	bool dirty = false;     ///< A param its Shared holds changed.
	/// The generation's leases on each oscillator's table, and the views last read through them (audio tier).
	std::array<plugin::ResourceHandle, 2> leases{plugin::kNoResource, plugin::kNoResource};
	std::array<const void*, 2> views{};
	/// The layer's mod matrix: its program (built with the generation), its LFOs' and envelopes' kinds, and its
	/// destinations' places: the row's params first (row_count of them), then level, pan, the four LFO rates, the
	/// parts' gain (row_count + 6) and the envelopes' params (row_count + 7 + 5·envelope + stage).
	mf::Program program{};
	std::array<mf::LfoSettings, 4> lfos{};
	std::array<mf::EnvSettings, 4> envelopes{};
	std::size_t row_count = 0;
	std::span<SlotMod> slots;      ///< Each pool slot's, in the pool's allocation.
	LayerMod* layer_mod = nullptr; ///< The layer LFOs and envelopes, in the pool's allocation.
	/// The layer pass's values (audio tier).
	std::array<float, mf::kMaxDestinations> layer_values{};
	/// What the amp program new parts start from was last built from: ENV 1's base params and settings (audio tier).
	std::array<float, 5> amp_base_params{};
	mf::EnvSettings amp_base_kind{};
	AmpMode amp_base_mode = AmpMode::NONE;
	/// A block's voices with a part whose gain envelopes rested, and with one still sounding (audio tier): a voice
	/// none of whose parts still sounds fades after the block renders.
	std::array<uint32_t, 64> resting{};
	std::array<uint32_t, 64> sounding{};
	bool note_started = false; ///< A note started since the last block: a layer LFO triggered by notes restarts.

	/// @brief The matrix for @p layer under row R (interaction tier). @return false when the matrix refuses its cables.
	template <class R, class Layer>
	bool set_matrix(const Layer& layer) {
		lfos = layer.lfos;
		envelopes = layer.envelopes;
		row_count = LayerDestinations<R>{layer.lfos, layer.envelopes}.row_count;
		return compile_layer<R>(layer, program) == mf::CompileError::NONE;
	}

	/// @brief `f(pool)` on the pool, if any.
	template <class F>
	void with_pool(const F& f) {
		std::visit(
		    [&]<class P>(P& p) {
			    if constexpr (!std::same_as<P, std::monostate>) {
				    f(*p.pool);
			    }
		    },
		    pool);
	}
	/// @return The pool's address (a note's key for it), or null.
	[[nodiscard]] const void* pool_address() const {
		return std::visit(
		    []<class P>(const P& p) -> const void* {
			    if constexpr (std::same_as<P, std::monostate>) {
				    return nullptr;
			    }
			    else {
				    return p.pool;
			    }
		    },
		    pool);
	}
	/// @return Its live parts.
	[[nodiscard]] std::size_t live_parts() const {
		return std::visit(
		    []<class P>(const P& p) -> std::size_t {
			    if constexpr (std::same_as<P, std::monostate>) {
				    return 0;
			    }
			    else {
				    return p.pool->live_parts();
			    }
		    },
		    pool);
	}
	/// @return One part more's cycles per sample.
	[[nodiscard]] float marginal_cost() const {
		return std::visit(
		    []<class P>(const P& p) -> float {
			    if constexpr (std::same_as<P, std::monostate>) {
				    return 0.f;
			    }
			    else {
				    return p.pool->marginal_cost(1);
			    }
		    },
		    pool);
	}
	/// @brief `f(facts)` for each of its voices, once.
	template <class F>
	void for_each_voice(const F& f) const {
		std::visit(
		    [&]<class P>(const P& p) {
			    if constexpr (!std::same_as<P, std::monostate>) {
				    std::array<uint32_t, kMaxPolyphony + synth::fp::kFadeSlots> seen{};
				    std::size_t count = 0;
				    p.pool->for_each_part([&](std::size_t /*slot*/, const auto& part) {
					    if (std::find(seen.begin(), seen.begin() + count, part.voice) != seen.begin() + count
					        || count == seen.size()) {
						    return;
					    }
					    seen[count++] = part.voice;
					    f(VoiceFacts{.voice = part.voice,
					                 .order = part.order,
					                 .released = part.released,
					                 .leaving = part.leaving});
				    });
			    }
		    },
		    pool);
	}
	/// @brief Every voice fades over the next block.
	void fade_all() {
		with_pool([](auto& p) {
			std::array<uint32_t, kMaxPolyphony + synth::fp::kFadeSlots> voices{};
			std::size_t count = 0;
			p.for_each_part([&](std::size_t /*slot*/, const auto& part) {
				if (count < voices.size()
				    && std::find(voices.begin(), voices.begin() + count, part.voice) == voices.begin() + count) {
					voices[count++] = part.voice;
				}
			});
			for (std::size_t i = 0; i < count; ++i) {
				p.fade(voices[i]);
			}
		});
	}
	/// @brief Notes a param change: one its Shared holds marks it dirty.
	void mark_param(plugin::ParamId local) {
		std::visit(
		    [&]<class P>(const P& /*p*/) {
			    if constexpr (!std::same_as<P, std::monostate>) {
				    dirty = dirty || P::Row::shared_param(local);
			    }
		    },
		    pool);
	}
	/// @brief Rebuilds and sets the pool's Shared and its bank costs from @p layer's sound and @p values (audio tier):
	/// a kept pool's sound may have changed, and with it what its banks cost. A changed Shared is an edit: the pool
	/// crosses its held notes over to it in the next block.
	template <class Layer>
	void rebuild_shared(const Layer& layer, std::span<const float> values, const RowContext& context) {
		std::visit(
		    [&]<class P>(P& p) {
			    if constexpr (!std::same_as<P, std::monostate>) {
				    using R = P::Row;
				    const auto& sound = std::get<typename R::Sound>(layer.engine);
				    p.shared = R::shared_for(sound, values, context);
				    p.pool->set_shared(p.shared);
				    p.pool->set_costs(R::costs_for(sound));
				    p.pool->set_fade_samples(static_cast<float>(context.max_block)); // a fade is the host's block
			    }
		    },
		    pool);
		dirty = false;
	}
	template <class Layer>
	void rebuild_if_dirty(const Layer& layer, std::span<const float> values, const RowContext& context) {
		if (dirty) {
			rebuild_shared(layer, values, context);
		}
	}
	/// @brief Renders a block of layer @p l and adds every part into @p left and @p right, as it renders: the matrix's
	/// layer pass and layer LFOs first, then each part's pass as the pool asks for its controls; a part's level and
	/// pan, modulated, are its mix gains.
	void render(uint32_t n, const LayerValues& values, std::size_t l, const RowContext& context, const NoteMap& notes,
	            const mf::Clock& clock, std::span<float> left, std::span<float> right) {
		std::visit(
		    [&]<class P>(P& p) {
			    if constexpr (!std::same_as<P, std::monostate>) {
				    using R = P::Row;
				    const Pass pass = layer_pass(n, values, l, context, clock, p.pool->held_parts());
				    // New parts start from the amp program the layer's own values make
				    const AmpMode base_mode = amp_mode_at(program.pooled >= 0 ? pass.depths[program.pooled_slot] : 0.f);
				    std::array<float, 5> base_params{};
				    std::copy_n(pass.bases.begin() + static_cast<std::ptrdiff_t>(row_count + 7), 5,
				                base_params.begin());
				    if (amp_base_mode != base_mode
				        || std::bit_cast<std::array<uint32_t, 5>>(base_params)
				               != std::bit_cast<std::array<uint32_t, 5>>(amp_base_params)
				        || !(amp_base_kind == envelopes[0])) {
					    p.pool->set_settings(R::settings_for(amp_program(base_mode, pass.bases, context), context));
					    amp_base_params = base_params;
					    amp_base_kind = envelopes[0];
					    amp_base_mode = base_mode;
				    }
				    std::size_t num_resting = 0;
				    std::size_t num_sounding = 0;
				    p.pool->render_into(
				        n,
				        [&](const P::Pool::Part& part, P::Pool::Blocks& blocks, P::Pool::PartSettings& settings) {
					        PartInput input{.on = part.on,
					                        .released = part.released,
					                        .release_at = part.release_due ? part.release_at : 0};
					        if (const Note* note = notes.find(p.pool, part.voice)) {
						        input.tuning = note->tuning;
						        input.brightness = note->brightness;
						        input.pressure = note->pressure;
					        }
					        SlotMod& slot = slots[p.pool->slot_of(part)];
					        // A part starting inside the block runs for its rest
					        const uint32_t samples = part.entering && part.entry < n ? n - part.entry : n;
					        part_pass(pass, part.voice, input, slot, samples, context, clock);
					        std::array<float, kMaxRowParams> row = values.row[l];
					        for (std::size_t d = 0; d < row_count; ++d) {
						        row[program.dests[d].id] = slot.values[d];
					        }
					        hand_amp<R>(part.released, slot, context, settings);
					        if (slot.amp_mode == AmpMode::HOLD) {
						        const bool done = part.released && gain_envelopes_rest(slot);
						        auto& list = done ? resting : sounding;
						        std::size_t& count = done ? num_resting : num_sounding;
						        if (count < list.size()) {
							        list[count++] = part.voice;
						        }
					        }
					        R::controls(p.shared, row, input, context, blocks);
				        },
				        [&](const P::Pool::Part& part) {
					        const SlotMod& slot = slots[p.pool->slot_of(part)];
					        const float level = slot.values[row_count] * slot.values[row_count + 6];
					        const float pan = slot.values[row_count + 1];
					        return synth::fp::StereoGain{.left = level * std::min(1.f, 1.f - pan),
					                                     .right = level * std::min(1.f, 1.f + pan)};
				        },
				        left, right);
				    // A voice fades once none of its parts still sounds (unison parts may rest apart)
				    const auto holds = [](const auto& list, std::size_t count, uint32_t v) {
					    return std::find(list.begin(), list.begin() + static_cast<std::ptrdiff_t>(count), v)
					           != list.begin() + static_cast<std::ptrdiff_t>(count);
				    };
				    for (std::size_t i = 0; i < num_resting; ++i) {
					    const uint32_t v = resting[i];
					    if (!holds(resting, i, v) && !holds(sounding, num_sounding, v)) {
						    p.pool->fade(v);
					    }
				    }
			    }
		    },
		    pool);
	}

	/// The amp mode a part whose pool cable has depth @p depth runs: ENV 1's program at depth 1; else a hold while any
	/// envelope (ENV 1 too, then the evaluator's) is on the gain; else a gate.
	[[nodiscard]] AmpMode amp_mode_at(float depth) const {
		if (program.pooled >= 0 && depth == 1.f) {
			return AmpMode::POOLED;
		}
		return program.gain_envs != 0 || program.pooled >= 0 ? AmpMode::HOLD : AmpMode::GATE;
	}
	/// The amp stage's program for @p mode, from @p values (by destination) for ENV 1's.
	[[nodiscard]] dsp::fp::Program amp_program(AmpMode mode, std::span<const float> values,
	                                           const RowContext& context) const {
		if (mode == AmpMode::POOLED) {
			return env_program_of(0, values, context);
		}
		dsp::fp::Program p;
		for (dsp::fp::Segment<float>& g : p.segments) {
			g = dsp::fp::detail::hold_segment(1.f);
		}
		if (mode == AmpMode::GATE) {
			p.segments[3] = dsp::fp::detail::segment(0.f, static_cast<float>(context.max_block), 0.f, dsp::fp::kOff);
			p.release = 3.f;
		}
		return p;
	}
	/// Hands @p slot 's pool lane the amp program its mode now asks for, when it differs from the one it runs: ENV 1's
	/// own, rebuilt when its params or settings change (a knob, an LFO, velocity onto attack reach a held note); a hold
	/// or a gate when the mode changes. A released part entering ENV 1's program or a gate is released again in it.
	template <class R, class Settings>
	void hand_amp(bool released, SlotMod& slot, const RowContext& context, Settings& settings) const {
		const AmpMode mode = amp_mode_at(slot.amp_depth);
		const AmpMode was = slot.amp_mode;
		slot.amp_mode = mode;
		if (mode == AmpMode::POOLED) {
			std::array<float, 5> params{};
			std::copy_n(slot.values.begin() + static_cast<std::ptrdiff_t>(row_count + 7), 5, params.begin());
			if (was == mode && slot.amp_kind == envelopes[0]
			    && std::bit_cast<std::array<uint32_t, 5>>(params)
			           == std::bit_cast<std::array<uint32_t, 5>>(slot.amp_params)) {
				return;
			}
			slot.amp_params = params;
			slot.amp_kind = envelopes[0];
		}
		else if (was == mode) {
			return;
		}
		settings.settings = R::settings_for(amp_program(mode, slot.values, context), context);
		settings.changed = true;
		settings.release = released && was != AmpMode::NONE && was != mode && mode != AmpMode::HOLD;
	}
	/// Whether every envelope on @p slot 's gain the evaluator applies rests (ENV 1's block copy too, when its pool
	/// cable is not at depth 1): a part one released and done, a layer one done.
	[[nodiscard]] bool gain_envelopes_rest(const SlotMod& slot) const {
		const uint32_t envs = program.gain_envs | (program.pooled >= 0 ? 1U : 0U);
		for (std::size_t k = 0; k < 4; ++k) {
			if ((envs & (1U << k)) == 0) {
				continue;
			}
			const bool part = envelopes[k].scope == mf::ModScope::PART;
			if (!dsp::fp::env_resting(part ? slot.envs : layer_mod->envs, k)) {
				return false;
			}
		}
		return true;
	}

	/// Whether a cable reads LFO @p k: one no cable reads is neither started nor moved on.
	[[nodiscard]] bool reads_lfo(std::size_t k) const {
		return program.reads(static_cast<mf::Source>(std::to_underlying(mf::Source::LFO_1) + k));
	}
	/// Whether layer envelope @p k runs: a layer-wide one a cable reads.
	[[nodiscard]] bool layer_envelope_runs(std::size_t k) const {
		return envelopes[k].scope == mf::ModScope::LAYER && reads_env(k);
	}
	/// Whether a cable reads envelope @p k: one no cable reads is neither started nor moved on.
	[[nodiscard]] bool reads_env(std::size_t k) const {
		return program.reads(static_cast<mf::Source>(std::to_underlying(mf::Source::ENV_1) + k));
	}
	/// Envelope @p k 's program from its params in @p values (by destination).
	[[nodiscard]] dsp::fp::Program env_program_of(std::size_t k, std::span<const float> values,
	                                              const RowContext& context) const {
		return env_program_from(k, values.subspan(row_count + 7 + (5 * k), 5), context);
	}
	/// Envelope @p k 's program from its five params (attack, hold, decay, sustain, release).
	[[nodiscard]] dsp::fp::Program env_program_from(std::size_t k, std::span<const float> five,
	                                                const RowContext& context) const {
		return mf::env_program(
		    envelopes[k],
		    {.attack = five[0], .hold = five[1], .decay = five[2], .sustain = five[3], .release = five[4]},
		    context.sample_rate);
	}

	/// What a block's part passes share: the destinations' bases, the depth slots, the layer's sources.
	struct Pass {
		std::array<float, mf::kMaxDestinations> bases{};
		std::array<float, mf::kDepthSlots> depths{};
		mf::Sources sources{};
		mf::Clock next{}; ///< The clock at the next block's first sample.
	};

	/// The layer pass: bases (each value plus the host's modulation), the layer LFOs started or restarted and read, the
	/// layer destinations evaluated, the layer LFOs advanced at their (modulated) rates.
	[[nodiscard]] Pass layer_pass(uint32_t n, const LayerValues& values, std::size_t l, const RowContext& context,
	                              const mf::Clock& clock, std::size_t held) {
		Pass pass;
		for (std::size_t d = 0; d < program.num_dests; ++d) {
			const mf::Destination& dest = program.dests[d];
			const float v = dest.id < kMaxRowParams
			                    ? values.row[l][dest.id] + values.row_mod[l][dest.id]
			                    : values.own[l][dest.id - kLevelParam] + values.own_mod[l][dest.id - kLevelParam];
			pass.bases[d] = std::clamp(v, dest.space.min, dest.space.max);
		}
		// The host's modulation reaches the depths and macros as it reaches every param: a knob moved
		for (std::size_t k = 0; k < mf::kDepthSlots; ++k) {
			pass.depths[k] = std::clamp(values.own[l][2 + k] + values.own_mod[l][2 + k], -1.f, 1.f);
		}
		for (std::size_t k = 0; k < 4; ++k) {
			pass.sources[std::to_underlying(mf::Source::MACRO_1) + k] =
			    std::clamp(values.own[l][18 + k] + values.own_mod[l][18 + k], 0.f, 1.f);
		}
		LayerMod& mod = *layer_mod;
		bool any_layer_lfo = false;
		for (std::size_t k = 0; k < 4; ++k) {
			const mf::LfoSettings& lfo = lfos[k];
			if (lfo.scope != mf::ModScope::LAYER || !reads_lfo(k)) {
				continue;
			}
			any_layer_lfo = true;
			if (!mod.started[k] || !(mod.kinds[k] == lfo) || (note_started && lfo.trigger == mf::LfoTrigger::NOTE)) {
				const uint32_t seed = mf::hash32(static_cast<uint32_t>((l << 8U) | k) ^ (++mod.restarts * 0x9E3779B9U));
				mf::lfo_start(lfo, mod.lfos, seed, clock, k);
				mod.kinds[k] = lfo;
				mod.started[k] = true;
			}
		}
		if (any_layer_lfo) {
			const std::array<float, 4> v = mf::lfo_values(lfos, mod.lfos);
			for (std::size_t k = 0; k < 4; ++k) {
				if (lfos[k].scope == mf::ModScope::LAYER && reads_lfo(k)) {
					pass.sources[std::to_underlying(mf::Source::LFO_1) + k] = v[k];
				}
			}
		}
		layer_envelopes(mod, pass, n, held, context);
		note_started = false;
		layer_values = pass.bases;
		mf::evaluate(program, mf::ModScope::LAYER, pass.sources, pass.depths, pass.bases, layer_values);
		std::copy_n(layer_values.begin() + static_cast<std::ptrdiff_t>(row_count + 7), mod.env_values.size(),
		            mod.env_values.begin());
		mod.env_values_known = true;
		pass.next = clock;
		if (clock.beat_valid && clock.playing) {
			pass.next.beat += (static_cast<double>(n) * static_cast<double>(clock.tempo))
			                  / (60.0 * static_cast<double>(context.sample_rate));
		}
		for (std::size_t k = 0; k < 4; ++k) {
			if (lfos[k].scope == mf::ModScope::LAYER && reads_lfo(k)) {
				const float hz = mf::lfo_hz(lfos[k], layer_values[row_count + 2 + k], clock);
				mf::lfo_advance(lfos[k], mod.lfos, hz, n, context.sample_rate, pass.next, k);
			}
		}
		return pass;
	}

	/// The layer envelopes over a block, from the params of the last pass (a new one's from the bases): one opens with
	/// the layer's first held note, and with each new note unless legato, and releases when no note is held. Their
	/// levels at the block's end are their sources.
	void layer_envelopes(LayerMod& mod, Pass& pass, uint32_t n, std::size_t held, const RowContext& context) {
		if (!layer_envelope_runs(0) && !layer_envelope_runs(1) && !layer_envelope_runs(2) && !layer_envelope_runs(3)) {
			mod.held = held;
			return;
		}
		std::array<dsp::fp::Program, 4> programs{};
		std::array<int32_t, 4> release_at{-1, -1, -1, -1};
		for (std::size_t k = 0; k < 4; ++k) {
			if (!layer_envelope_runs(k)) {
				continue;
			}
			const mf::EnvSettings& env = envelopes[k];
			// The last pass's params, kept with the pool (a new state that keeps it keeps them); the bases at first
			programs[k] = mod.env_values_known
			                  ? env_program_from(k, std::span<const float>{mod.env_values}.subspan(5 * k, 5), context)
			                  : env_program_of(k, pass.bases, context);
			// A new kind runs on from the stage and phase there are, as a part's amp envelope does
			const bool opens = note_started && (!env.legato || mod.held == 0 || dsp::fp::env_released(mod.envs, k));
			if (!mod.env_started[k] || opens) {
				if (opens || held > 0) {
					dsp::fp::env_start(programs[k], mod.envs, k);
				}
				mod.env_started[k] = true;
			}
			if (held == 0 && !dsp::fp::env_released(mod.envs, k) && !dsp::fp::env_resting(mod.envs, k)) {
				release_at[k] = 0;
			}
		}
		mod.held = held;
		dsp::fp::env_advance<dsp::Pack<float, 4>>(programs, mod.envs, n, release_at);
		for (std::size_t k = 0; k < 4; ++k) {
			if (layer_envelope_runs(k)) {
				pass.sources[std::to_underlying(mf::Source::ENV_1) + k] = mod.envs.level.get(k);
			}
		}
	}

	/// A part's pass: its slot restarted for a new part (its part LFOs started), its sources, its destinations
	/// evaluated over the layer pass's values, its part LFOs advanced.
	void part_pass(const Pass& pass, uint32_t voice, const PartInput& input, SlotMod& slot, uint32_t n,
	               const RowContext& context, const mf::Clock& clock) const {
		const synth::fp::NoteOn& on = input.on;
		const bool fresh = !slot.started || slot.voice != voice || slot.unison != on.unison_part;
		if (fresh) {
			slot = SlotMod{.voice = voice, .unison = on.unison_part, .started = true};
		}
		// A part LFO starts the first block a cable reads it, and again when its kind changes
		bool reads_part_lfo = false;
		for (std::size_t k = 0; k < 4; ++k) {
			reads_part_lfo = reads_part_lfo || (lfos[k].scope == mf::ModScope::PART && reads_lfo(k));
			if (lfos[k].scope == mf::ModScope::PART && reads_lfo(k)
			    && (!slot.lfo_started[k] || !(slot.lfo_kinds[k] == lfos[k]))) {
				const uint32_t seed =
				    mf::hash32((voice * 0x9E3779B9U) ^ (on.unison_part << 16U) ^ (0x1F3D5B79U * (k + 1)));
				mf::lfo_start(lfos[k], slot.lfos, seed, clock, k);
				slot.lfo_kinds[k] = lfos[k];
				slot.lfo_started[k] = true;
			}
		}
		mf::Sources sources = pass.sources;
		const auto at = [&](mf::Source s) -> float& { return sources[std::to_underlying(s)]; };
		at(mf::Source::VELOCITY) = on.velocity;
		at(mf::Source::NOTE) = std::clamp((on.note - 60.f) / 64.f, -1.f, 1.f);
		at(mf::Source::MPE_X) = std::clamp(input.tuning / 48.f, -1.f, 1.f);
		at(mf::Source::MPE_Y) = input.brightness;
		at(mf::Source::MPE_Z) = input.pressure;
		at(mf::Source::RANDOM) = mf::draw(mf::hash32((voice * 0x9E3779B9U) ^ on.unison_part), 0);
		at(mf::Source::UNISON) =
		    on.unison_count > 1
		        ? ((2.f * static_cast<float>(on.unison_part)) / static_cast<float>(on.unison_count - 1)) - 1.f
		        : 0.f;
		if (reads_part_lfo) {
			const std::array<float, 4> v = mf::lfo_values(lfos, slot.lfos);
			for (std::size_t k = 0; k < 4; ++k) {
				if (lfos[k].scope == mf::ModScope::PART && reads_lfo(k)) {
					sources[std::to_underlying(mf::Source::LFO_1) + k] = v[k];
				}
			}
		}
		part_envelopes(slot, input, fresh ? std::span<const float>{layer_values} : std::span<const float>{slot.values},
		               n, context, sources, program.pooled >= 0 && pass.depths[program.pooled_slot] == 1.f);
		slot.values = layer_values;
		mf::evaluate(program, mf::ModScope::PART, sources, pass.depths, pass.bases, slot.values, &slot.amp_depth);
		for (std::size_t k = 0; k < 4; ++k) {
			if (lfos[k].scope == mf::ModScope::PART && reads_lfo(k)) {
				const float hz = mf::lfo_hz(lfos[k], slot.values[row_count + 2 + k], clock);
				mf::lfo_advance(lfos[k], slot.lfos, hz, n, context.sample_rate, pass.next, k);
			}
		}
	}
	/// A part's envelopes over a block, from @p params (the last pass's values; a new part's the layer's): each opens
	/// with its part, and releases on its note-off's sample. Their levels at the block's end are their sources.
	void part_envelopes(SlotMod& slot, const PartInput& input, std::span<const float> params, uint32_t n,
	                    const RowContext& context, mf::Sources& sources, bool pass_depth_one) const {
		// While the pool applies ENV 1 alone (its cable at depth 1, no other reader), its block copy is not needed
		const bool env1_pooled = program.pooled_alone && pass_depth_one;
		const auto runs = [&](std::size_t k) {
			return envelopes[k].scope == mf::ModScope::PART && reads_env(k) && (k != 0 || !env1_pooled);
		};
		if (!runs(0) && !runs(1) && !runs(2) && !runs(3)) {
			return;
		}
		std::array<dsp::fp::Program, 4> programs{};
		std::array<int32_t, 4> release_at{-1, -1, -1, -1};
		for (std::size_t k = 0; k < 4; ++k) {
			if (!runs(k)) {
				continue;
			}
			programs[k] = env_program_of(k, params, context);
			// A new kind runs on from the stage and phase there are, as the amp envelope does in the pool
			if (!slot.env_started[k]) {
				dsp::fp::env_start(programs[k], slot.envs, k);
				slot.env_started[k] = true;
			}
			if (input.released && !dsp::fp::env_released(slot.envs, k)) {
				release_at[k] = static_cast<int32_t>(input.release_at);
			}
		}
		dsp::fp::env_advance<dsp::Pack<float, 4>>(programs, slot.envs, n, release_at);
		for (std::size_t k = 0; k < 4; ++k) {
			if (envelopes[k].scope == mf::ModScope::PART && reads_env(k)) {
				sources[std::to_underlying(mf::Source::ENV_1) + k] = slot.envs.level.get(k);
			}
		}
	}

	/// @brief `f(pool address, voice)` for each voice the last render retired.
	template <class F>
	void for_each_retired(const F& f) const {
		std::visit(
		    [&]<class P>(const P& p) {
			    if constexpr (!std::same_as<P, std::monostate>) {
				    for (const uint32_t v : p.pool->retired_voices()) {
					    f(static_cast<const void*>(p.pool), v);
				    }
			    }
		    },
		    pool);
	}
};

/// @brief A state with its layers' pools.
template <class... Rows>
struct Generation {
	State<Rows...> state{};     ///< The state it plays (the audio tier writes its tables' views into it).
	State<Rows...> requested{}; ///< The state as set (interaction tier only).
	std::array<LayerRun<Rows...>, kMaxLayers> layers{};
	std::size_t layer_count = 0;
	int source = -1; ///< The generation it was built from (its inherited pools' source), or −1.
	std::atomic<Phase> phase{Phase::FREE};

	/// @brief Builds this generation for @p s (interaction tier): each layer keeps the pool of generation @p from_index
	/// (@p from) where its row and polyphony are unchanged (marking that layer of @p from handed on), else gets a new
	/// pool from @p host.
	/// @details @p from may be playing: only what the interaction tier owns is read from it (which pool, its memory,
	/// its polyphony); the audio tier's own fields (the Shared it last set, dirty marks, views) start afresh here.
	/// @return false, with nothing kept or allocated, when memory runs out.
	template <class H>
	bool build(const State<Rows...>& s, Generation* from, int from_index, H& host) {
		state = s;
		requested = s;
		layer_count = std::clamp<std::size_t>(s.layer_count, 1, kMaxLayers);
		source = from != nullptr ? from_index : -1;
		for (std::size_t l = 0; l < layer_count; ++l) {
			bool ok = true;
			with_row<Rows...>(s.layers[l].engine.index(),
			                  [&]<class R> { ok = layers[l].template set_matrix<R>(s.layers[l]); });
			if (!ok) {
				layers = {};
				return false; // cables the matrix refuses: nothing allocated
			}
		}
		for (std::size_t l = 0; l < layer_count; ++l) {
			const auto& layer = s.layers[l];
			const std::size_t row = layer.engine.index();
			const uint8_t polyphony = std::clamp<uint8_t>(layer.polyphony, 1, kMaxPolyphony);
			const bool same_row = from != nullptr && l < from->layer_count && from->layers[l].pool.index() == row + 1;
			const LayerRun<Rows...> matrix = layers[l];
			if (same_row && from->layers[l].polyphony == polyphony) {
				inherit(l, from->layers[l]);
				keep_matrix(layers[l], matrix);
				lease(l, host);
				continue;
			}
			bool made = false;
			with_row<Rows...>(row, [&]<class R> { made = make_pool<R>(l, layer, polyphony, host); });
			if (!made) {
				unwind(from, host);
				return false;
			}
			keep_matrix(layers[l], matrix);
			lease(l, host);
		}
		return true;
	}

	/// @brief @p run takes the matrix set_matrix gave @p from: its program, LFO and envelope kinds and row count.
	static void keep_matrix(LayerRun<Rows...>& run, const LayerRun<Rows...>& from) {
		run.program = from.program;
		run.lfos = from.lfos;
		run.envelopes = from.envelopes;
		run.row_count = from.row_count;
	}

	/// @brief Undoes a generation the audio tier never took (interaction tier): its inherited pools go back to @p from
	/// (no longer handed on), its own pools are freed, its leases released.
	template <class H>
	void unwind(Generation* from, H& host) {
		for (std::size_t l = 0; l < layers.size(); ++l) {
			if (layers[l].inherited && from != nullptr) {
				from->layers[l].handed_on = false;
				layers[l].memory = nullptr; // from owns it again
			}
		}
		free(host);
	}

	/// @brief Reads each layer's leased tables into its sound (audio tier); a layer whose view changed is marked dirty,
	/// so its Shared is rebuilt before it renders.
	template <class H>
	void read_tables(const H& host) {
		for (std::size_t l = 0; l < layer_count; ++l) {
			LayerRun<Rows...>& run = layers[l];
			for (std::size_t k = 0; k < run.leases.size(); ++k) {
				if (run.leases[k] == plugin::kNoResource) {
					continue;
				}
				const void* view = host.view(run.leases[k]);
				if (view == run.views[k]) {
					continue;
				}
				run.views[k] = view;
				with_row<Rows...>(state.layers[l].engine.index(), [&]<class R> {
					R::set_table(std::get<typename R::Sound>(state.layers[l].engine), k, view);
				});
				run.dirty = true;
			}
		}
	}

	/// @brief Frees the pools this generation owns (interaction tier) and empties it.
	template <class H>
	void free(H& host) {
		for (LayerRun<Rows...>& run : layers) {
			if (!run.handed_on && run.memory != nullptr) {
				std::visit(
				    []<class P>(P& p) {
					    if constexpr (!std::same_as<P, std::monostate>) {
						    std::destroy_at(p.pool);
					    }
				    },
				    run.pool);
				host.free(run.memory);
			}
			for (const plugin::ResourceHandle h : run.leases) {
				if (h != plugin::kNoResource) {
					host.release(h);
				}
			}
			run = {};
		}
		layer_count = 0;
		source = -1;
		phase.store(Phase::FREE, std::memory_order_relaxed);
	}

	/// @return The live parts of every pool it plays.
	[[nodiscard]] std::size_t live_parts() const {
		std::size_t n = 0;
		for (std::size_t l = 0; l < layer_count; ++l) {
			n += layers[l].live_parts();
		}
		return n;
	}

private:
	/// Layer @p l plays @p given's pool: only the pool's address, memory and capacity are taken (the interaction
	/// tier's), and @p given is marked handed on.
	void inherit(std::size_t l, LayerRun<Rows...>& given) {
		layers[l] = {};
		std::visit(
		    [&]<class P>(const P& p) {
			    if constexpr (!std::same_as<P, std::monostate>) {
				    layers[l].pool = P{.pool = p.pool, .shared = {}};
			    }
		    },
		    given.pool);
		layers[l].memory = given.memory;
		layers[l].polyphony = given.polyphony;
		layers[l].slots = given.slots;
		layers[l].layer_mod = given.layer_mod;
		layers[l].inherited = true;
		given.handed_on = true;
	}

	/// Leases layer @p l's tables: each oscillator its row reads one for, by the layer's path for it; the sound reads
	/// none until the view arrives.
	template <class H>
	void lease(std::size_t l, H& host) {
		auto& layer = state.layers[l];
		with_row<Rows...>(layer.engine.index(), [&]<class R> {
			auto& sound = std::get<typename R::Sound>(layer.engine);
			for (std::size_t k = 0; k < layers[l].leases.size(); ++k) {
				R::set_table(sound, k, nullptr);
				if (R::reads_table(sound, k) && !layer.wavetables[k].empty()) {
					layers[l].leases[k] =
					    host.request(plugin::ResourceKind::FLOAT_WAVETABLE, layer.wavetables[k].view());
				}
			}
		});
	}

	template <class R, class Layer, class H>
	bool make_pool(std::size_t l, const Layer& layer, uint8_t polyphony, H& host) {
		using Pool = RowPool<R>::Pool;
		constexpr std::size_t kAlign = std::max(alignof(Pool), Pool::kStorageAlign);
		constexpr std::size_t kHead = (sizeof(Pool) + kAlign - 1) / kAlign * kAlign;
		static_assert(alignof(SlotMod) <= kAlign && alignof(LayerMod) <= alignof(SlotMod));
		const std::size_t storage = Pool::storage_bytes(polyphony);
		const std::size_t mod_at = kHead + ((storage + alignof(SlotMod) - 1) / alignof(SlotMod) * alignof(SlotMod));
		const std::size_t slots_at =
		    mod_at + ((sizeof(LayerMod) + alignof(SlotMod) - 1) / alignof(SlotMod) * alignof(SlotMod));
		const std::size_t slot_count = polyphony + synth::fp::kFadeSlots;
		const std::size_t bytes = slots_at + (slot_count * sizeof(SlotMod));
		void* memory = host.allocate(bytes, kAlign, plugin::Placement::FAST);
		if (memory == nullptr) {
			return false;
		}
		auto* base = static_cast<std::byte*>(memory);
		const auto& sound = std::get<typename R::Sound>(layer.engine);
		// The allocation is raw bytes from the host: the pool object is made at its head, its storage after.
		Pool* pool = std::construct_at(static_cast<Pool*>(memory), std::span<std::byte>{base + kHead, storage},
		                               polyphony, R::costs_for(sound));
		// The slots' modulation is made in the same raw bytes, after the pool's storage
		auto* slots = reinterpret_cast<SlotMod*>(base + slots_at); // NOLINT(*-reinterpret-cast): raw host bytes
		for (std::size_t k = 0; k < slot_count; ++k) {
			std::construct_at(slots + k); // NOLINT(cppcoreguidelines-pro-bounds-pointer-arithmetic)
		}
		layers[l] = {};
		layers[l].pool = RowPool<R>{.pool = pool, .shared = {}};
		layers[l].memory = memory;
		layers[l].polyphony = polyphony;
		layers[l].slots = {slots, slot_count};
		// NOLINTNEXTLINE(*-reinterpret-cast): raw host bytes
		layers[l].layer_mod = std::construct_at(reinterpret_cast<LayerMod*>(base + mod_at));
		return true;
	}
};

} // namespace deluge::instruments::fp
