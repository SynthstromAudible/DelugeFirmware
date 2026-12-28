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

module;

#include "effects/slot_chain.h"
#include "effects/slot_state.h"
#include "plugin/events.h"
#include "plugin/types/activate.h"
#include "plugin/types/engine_view.h"
#include "plugin/types/float_param.h"
#include "plugin/types/param.h"
#include "plugin/types/placement.h"
#include "plugin/types/resource.h"
#include <clap/host.h>

/// @file
/// @brief A generation of the modern instrument: a state with what it holds (its layers' pools and leases), built on
/// the interaction tier, played on the audio tier, retired after the block that replaced it, freed on the
/// interaction tier.
export module deluge.instruments.modern.audio.layers:generation;

import std.compat;
import deluge.base.text.number_format;
import deluge.dsp.drivers;
import deluge.dsp.fp.envelope;
import deluge.dsp.vector;
import deluge.instruments.modern.audio.matrix;
import deluge.instruments.modern.audio.pool;
import deluge.instruments.modern.audio.rows;
import deluge.instruments.modern.state;
import :params;
import :destinations;
import :notes;

namespace deluge::instruments::modern::audio::layers {

namespace matrix = instruments::modern::audio::matrix;

} // namespace deluge::instruments::modern::audio::layers

export namespace deluge::instruments::modern::audio::layers {

/// @brief The params' values the audio tier reads.
struct LayerValues {
	std::array<std::array<float, modern::state::kMaxRowParams>, modern::state::kMaxLayers>
	    row{}; ///< Each layer's row params, by id.
	std::array<std::array<float, modern::state::kLayerParamCount>, modern::state::kMaxLayers>
	    own{}; ///< Each layer's own (kLayerParams' order).
	/// The host's modulation of each (ParamMod's amount, in plain units), added to the value as a knob moved.
	std::array<std::array<float, modern::state::kMaxRowParams>, modern::state::kMaxLayers> row_mod{};
	std::array<std::array<float, modern::state::kLayerParamCount>, modern::state::kMaxLayers> own_mod{};
	/// Each layer's slot params, by the slot's position in the playing generation's chain and the param's index there.
	using SlotValues = std::array<std::array<float, modern::state::kSlotParamStride>, effects::kMaxSlots>;
	std::array<SlotValues, modern::state::kMaxLayers> slot{};
	std::array<SlotValues, modern::state::kMaxLayers> slot_mod{};
};

/// @brief What a generation builds its layers' slot chains with: the clap_host_t its effects see, the kind list's
/// factory and the activation.
struct SlotHost {
	const clap_host_t* host = nullptr;
	effects::KindFactory factory = nullptr;
	plugin::Activate activate{};
};

namespace detail {
/// @brief A table request's path, in a fixed buffer: formed on the interaction tier, which allocates only through the
/// host.
struct LeasePath {
	static constexpr std::size_t kCapacity =
	    modern::state::kPathLength + 32; ///< A path, `@` and a rate's ten digits, with room.
	std::array<char, kCapacity> text{};
	std::size_t size = 0;
	[[nodiscard]] constexpr std::string_view view() const { return {text.data(), size}; }
};

/// @brief The path a layer's table request names: a built-in's with its read rate in Hz (`builtin:<name>@<rate>`),
/// any other unchanged (a path past the buffer cut, as Path cuts one).
[[nodiscard]] inline LeasePath lease_path(std::string_view path, uint32_t read_rate_hz) {
	constexpr std::size_t kRateRoom = 11; // '@' and ten digits
	LeasePath out;
	const std::size_t n = std::min(path.size(), LeasePath::kCapacity - kRateRoom);
	std::copy_n(path.begin(), n, out.text.begin());
	out.size = n;
	if (path.starts_with("builtin:")) {
		out.text[out.size++] = '@';
		std::array<char, 11> digits{};
		const std::string_view rate = deluge::base::text::format_int(digits, read_rate_hz);
		const std::size_t room = std::min(rate.size(), out.text.size() - out.size);
		std::copy_n(rate.begin(), room, out.text.begin() + static_cast<std::ptrdiff_t>(out.size));
		out.size += room;
	}
	return out;
}
} // namespace detail

/// @brief What a part's amp stage runs: ENV 1's program (its cable the pool's, at depth 1), a hold at 1 that ignores
/// its gate-off (block-rate envelopes on the gain end the part), or a gate that ends a block after its note. The hold
/// and the gate number their stages as an ADSR does (0 to 2 held, 3 the release), so a part moves between them, and to
/// ENV 1's, from the stage it is in.
enum class AmpMode : uint8_t { None, Pooled, Hold, Gate };

/// @brief A part's own modulation state, over V (a lane per part: f32 for one, a Pack for a bank's): its part LFOs and
/// envelopes (LFO k, envelope k of every lane in one bank), what later blocks read of its modulated values (its mix,
/// its envelopes' params) and the amp program its pool lane runs. The pool keeps it in the part's
/// lane, beside its stages' states, and moves it with the part.
template <class V>
struct PartModT {
	using U = dsp::U32Of<V>;
	std::array<matrix::LfoBank<V>, 4> lfos{};    ///< Its part LFOs.
	std::array<std::array<U, 3>, 4> lfo_stamp{}; ///< The settings each LFO was started with (lfo_stamp()).
	std::array<V, 4> lfo_started{};              ///< 1 once each has started.
	std::array<dsp::fp::EnvBank<V>, 4> envs{};   ///< Its part envelopes.
	std::array<V, 4> env_started{};              ///< 1 once each has started.
	std::array<V, 20> env_params{};              ///< Each envelope's five params from the last pass.
	V mix{};                                     ///< Its level times its gain, from the last pass.
	V pan{};                                     ///< Its pan, from the last pass.
	V amp_mode{};                                ///< The AmpMode its pool lane runs.
	std::array<V, 5> amp_params{};               ///< ENV 1's params its Pooled program was built from.
	std::array<U, 4> amp_stamp{};                ///< ENV 1's settings it was built from (env_stamp()).
	V amp_depth{};                               ///< The pool's ENV 1 cable's depth this block (0: none).
	V started{}; ///< 1 once its part's first pass has run (the pool starts a new part's state at 0).
	// NOLINTNEXTLINE(readability-identifier-naming): `fields` is the name set_lane requires.
	static constexpr auto fields = std::make_tuple(
	    &PartModT::lfos, &PartModT::lfo_stamp, &PartModT::lfo_started, &PartModT::envs, &PartModT::env_started,
	    &PartModT::env_params, &PartModT::mix, &PartModT::pan, &PartModT::amp_mode, &PartModT::amp_params,
	    &PartModT::amp_stamp, &PartModT::amp_depth, &PartModT::started);
};

/// @brief A lane's part for a pass: its note's inputs and its voice (0: an empty lane).
struct LaneInput {
	modern::audio::rows::PartInput input{};
	uint32_t voice = 0;
};

/// @brief An LFO's settings as words, exactly: equal words are the same kind (no restart).
[[nodiscard]] inline std::array<uint32_t, 3> lfo_stamp(const matrix::LfoSettings& s) {
	return {static_cast<uint32_t>(s.scope) | (static_cast<uint32_t>(s.trigger) << 8U)
	            | (static_cast<uint32_t>(s.sync) << 16U) | (static_cast<uint32_t>(s.feel) << 24U),
	        static_cast<uint32_t>(s.shape), std::bit_cast<uint32_t>(s.phase)};
}
/// @brief An envelope's settings as words, exactly.
[[nodiscard]] inline std::array<uint32_t, 4> env_stamp(const matrix::EnvSettings& s) {
	return {static_cast<uint32_t>(s.kind) | (static_cast<uint32_t>(s.scope) << 8U)
	            | (static_cast<uint32_t>(s.retrigger) << 16U) | (static_cast<uint32_t>(s.legato) << 24U),
	        std::bit_cast<uint32_t>(s.attack_curve), std::bit_cast<uint32_t>(s.decay_curve),
	        std::bit_cast<uint32_t>(s.release_curve)};
}
/// @brief Whether lane @p k of @p stored holds @p words.
template <class U, std::size_t K>
[[nodiscard]] bool holds_stamp(const std::array<U, K>& stored, std::size_t k, const std::array<uint32_t, K>& words) {
	for (std::size_t j = 0; j < K; ++j) {
		if (dsp::lane_of(stored[j], k) != words[j]) {
			return false;
		}
	}
	return true;
}
/// @brief Lane @p k of @p stored set to @p words.
template <class U, std::size_t K>
void set_stamp(std::array<U, K>& stored, std::size_t k, const std::array<uint32_t, K>& words) {
	for (std::size_t j = 0; j < K; ++j) {
		dsp::put_lane(stored[j], k, words[j]);
	}
}

/// @brief A layer's LFOs and envelopes, kept with its pool (in the pool's allocation) so a new state that keeps the
/// pool keeps them running: each LFO with the kind it was started as, the restarts so far (each restart draws anew),
/// and the envelopes' params as the last pass left them.
struct LayerMod {
	matrix::LfoBank<dsp::Pack<float, 4>> lfos{}; ///< Its four layer LFOs, one per lane.
	std::array<matrix::LfoSettings, 4> kinds{};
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
	Free,    ///< Holds nothing.
	Built,   ///< Built and handed over; not yet taken.
	Current, ///< Playing.
	Fading,  ///< Replaced at this block's edge: renders it faded.
	Retired, ///< Done: the interaction tier frees it.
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
	using Pool = instruments::modern::audio::pool::VoicePool<typename R::Chain, 128, PartModT>;
	static_assert(std::same_as<typename R::Blocks, typename Pool::Blocks>);
	static_assert(std::same_as<typename R::Shared, typename Pool::Shared>);
	static_assert(std::same_as<typename R::Settings, typename Pool::Settings>);
	Pool* pool = nullptr;
	R::Shared shared{};
	R::Sound sound{}; ///< The sound the Shared and the parts' settings were last built from.
};

/// @brief Calls `f.template operator()<R>()` for the row at @p index of Rows.
template <class... Rows, class F>
void with_row(std::size_t index, const F& f) {
	std::size_t i = 0;
	std::ignore = ((i++ == index ? (f.template operator()<Rows>(), true) : false) || ...);
}

/// @brief One layer's pool in a generation.
static_assert(modern::state::kMaxRowParams <= plugin::kEngineViewParams, "an engine view holds every row param");

template <class... Rows>
struct LayerRun {
	std::variant<std::monostate, RowPool<Rows>...> pool{};
	/// The pool's allocation. The generation that plays the pool last frees it: one whose layer is handed on does not.
	void* memory = nullptr;
	/// The slots' lines (capacity × line_stride), for an engine that keeps a line per voice; freed with `memory`.
	void* lines = nullptr;
	std::size_t line_bytes = 0; ///< The engine's bytes per slot the lines were made for.
	bool lines_spilled = false; ///< Render had no room: the lines are Large (counted, never moved).
	uint8_t polyphony = 0;      ///< The pool's polyphony.
	bool handed_on = false;     ///< A newer generation plays this pool: this one must not fade or free it.
	bool inherited = false;     ///< The pool came from the generation this one was built from (its `source`).
	bool dirty = false;         ///< A param its Shared holds changed.
	/// The generation's leases on each oscillator's table, and the views last read through them (audio tier).
	std::array<plugin::ResourceHandle, modern::audio::rows::kMaxRowTables> leases = [] {
		std::array<plugin::ResourceHandle, modern::audio::rows::kMaxRowTables> none{};
		none.fill(plugin::kNoResource);
		return none;
	}();
	std::array<const void*, modern::audio::rows::kMaxRowTables> views{};
	/// The layer's mod matrix: its program (built with the generation), its LFOs' and envelopes' kinds, and its
	/// destinations' places: the row's params first (row_count of them), then level, pan, the four LFO rates, the
	/// parts' gain (row_count + 6) and the envelopes' params (row_count + 7 + 5·envelope + stage).
	matrix::Program program{};
	std::array<matrix::LfoSettings, 4> lfos{};
	std::array<matrix::EnvSettings, 4> envelopes{};
	std::size_t row_count = 0;
	LayerMod* layer_mod = nullptr; ///< The layer LFOs and envelopes, in the pool's allocation.
	/// The layer pass's values (audio tier).
	std::array<float, matrix::kMaxDestinations> layer_values{};
	/// What the amp program new parts start from was last built from: ENV 1's base params and settings (audio tier).
	std::array<float, 5> amp_base_params{};
	std::array<uint32_t, 4> amp_base_stamp{};
	AmpMode amp_base_mode = AmpMode::None;
	/// The sound changed (rebuild_shared): the pool's settings are rebuilt at the next block whatever ENV 1 does, as
	/// settings_for reads the sound's per-part choices (a resonator's kinds).
	bool settings_stale = true;
	/// A block's voices with a part whose gain envelopes rested, and with one still sounding (audio tier): a voice
	/// none of whose parts still sounds fades after the block renders.
	std::array<uint32_t, 64> resting{};
	std::array<uint32_t, 64> sounding{};
	/// Where this block's engine view goes: the host's record while this is the playing generation's watched layer,
	/// else null (audio tier).
	plugin::EngineView* view = nullptr;
	/// The part the view last followed (its steal order), how old it was at the block's start, and the block's
	/// length then, to age it by at the next (audio tier).
	uint32_t view_order = 0;
	uint32_t view_age = 0;
	uint32_t view_last_n = 0;
	bool view_held = false;
	bool note_started = false; ///< A note started since the last block: a layer LFO triggered by notes restarts.
	/// The slot program: the cables onto the layer's slot params, evaluated after the layer pass (built with the
	/// generation), and each of its destinations' place: its slot's position, the param's index there, the kind's param
	/// id and range.
	struct SlotTarget {
		uint8_t position = 0;
		uint8_t index = 0;
		plugin::ParamId param{};
		float min = 0.f;
		float max = 1.f;
	};
	matrix::Program slot_program{};
	std::array<SlotTarget, kMaxSlotDestinations> slot_targets{};
	std::size_t slot_target_count = 0;
	/// The values last handed each slot, by position and index; NaN until handed (audio tier).
	LayerValues::SlotValues slot_sent{};
	/// The layer pass's sources and depths, which the slot program reads (audio tier).
	matrix::Sources slot_sources{};
	std::array<float, matrix::kDepthSlots> slot_depths{};

	/// @brief The matrix for @p layer under row R (interaction tier), its slot program's included. @return false when
	/// the matrix refuses its cables.
	template <class R, class Layer>
	bool set_matrix(const Layer& layer) {
		lfos = layer.lfos;
		envelopes = layer.envelopes;
		row_count = LayerDestinations<R>{layer.lfos, layer.envelopes}.row_count;
		const LayerSlots slots{layer.slots};
		slot_target_count = 0;
		for (std::size_t k = 0; k < slots.count; ++k) {
			const std::span<const plugin::FloatParam> params = slots.slots[k].params;
			for (std::size_t i = 0; i < params.size() && slot_target_count < slot_targets.size(); ++i) {
				if (const std::optional<uint32_t> index = slot_index(params[i], i)) {
					slot_targets[slot_target_count++] = {.position = static_cast<uint8_t>(k),
					                                     .index = static_cast<uint8_t>(*index),
					                                     .param = params[i].id,
					                                     .min = params[i].min,
					                                     .max = params[i].max};
				}
			}
		}
		for (auto& slot : slot_sent) {
			slot.fill(std::numeric_limits<float>::quiet_NaN());
		}
		return compile_layer<R>(layer, program) == matrix::CompileError::None
		       && compile_slots(layer, slots.view(), slot_program) == matrix::CompileError::None;
	}

	/// @brief The slots' values this block (audio tier, after the layer pass): each slot param's value plus the host's
	/// modulation, the slot program's cables added; each that changed since the last block handed to its slot's list
	/// in @p out as a ParamValue.
	template <std::size_t N>
	void slot_events(const LayerValues& values, std::size_t l,
	                 std::array<plugin::EventList<N>, effects::kMaxSlots>& out) {
		std::array<float, matrix::kMaxDestinations> bases{};
		for (std::size_t d = 0; d < slot_target_count; ++d) {
			const SlotTarget& t = slot_targets[d];
			bases[d] =
			    std::clamp(values.slot[l][t.position][t.index] + values.slot_mod[l][t.position][t.index], t.min, t.max);
		}
		std::array<float, matrix::kMaxDestinations> now = bases;
		if (slot_program.pass[std::to_underlying(matrix::ModScope::Layer)].num_param > 0) {
			matrix::evaluate(slot_program, matrix::ModScope::Layer, slot_sources, slot_depths, bases, now);
		}
		for (std::size_t d = 0; d < slot_target_count; ++d) {
			const SlotTarget& t = slot_targets[d];
			float& sent = slot_sent[t.position][t.index];
			if (now[d] != sent) {
				sent = now[d];
				std::ignore =
				    out[t.position].push({.offset = 0, .body = plugin::ParamValue{.id = t.param, .value = now[d]}});
			}
		}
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
				    std::array<uint32_t, modern::state::kMaxPolyphony + instruments::modern::audio::pool::kFadeSlots>
				        seen{};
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
			std::array<uint32_t, modern::state::kMaxPolyphony + instruments::modern::audio::pool::kFadeSlots> voices{};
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
	/// @brief Copies the row's values of the newest sounding part in @p parts (newer than @p newest, when
	/// @p newest_seen) into the view: lane k of each of the first @p count of @p row.
	template <class Parts, class Row>
	void report_newest(const Parts& parts, const Row& row, std::size_t count, bool& newest_seen, uint32_t& newest) {
		for (std::size_t k = 0; k < parts.size(); ++k) {
			const auto* part = parts[k];
			if (part == nullptr || part->leaving || (newest_seen && part->order <= newest)) {
				continue;
			}
			newest_seen = true;
			newest = part->order;
			for (std::size_t id = 0; id < count; ++id) {
				view->params[id] = dsp::lane_of(row[id], k);
			}
		}
	}
	/// @brief After a block of @p n: the view sounds when a part did, aged from the block it started in (0 then), its
	/// row's extras filled.
	template <class R>
	void age_view(uint32_t n, bool newest_seen, uint32_t newest, const modern::audio::rows::RowContext& context) {
		if (newest_seen) {
			view_age = view_held && newest == view_order ? view_age + view_last_n : 0;
			view_order = newest;
			view->sounding = true;
			view->age_samples = view_age;
			if constexpr (requires { R::report(view_age, context, view->extra); }) {
				R::report(view_age, context, view->extra);
			}
		}
		view_held = newest_seen;
		view_last_n = n;
	}
	/// @brief Rebuilds and sets the pool's Shared and its bank costs from @p layer's sound and @p values (audio tier):
	/// a kept pool's sound may have changed, and with it what its banks cost. A changed Shared is an edit: the pool
	/// crosses its held notes over to it in the next block.
	template <class Layer>
	void rebuild_shared(const Layer& layer, std::span<const float> values,
	                    const modern::audio::rows::RowContext& context) {
		std::visit(
		    [&]<class P>(P& p) {
			    if constexpr (!std::same_as<P, std::monostate>) {
				    using R = P::Row;
				    const auto& sound = std::get<typename R::Sound>(layer.engine);
				    p.shared = R::shared_for(sound, values, context);
				    p.sound = sound;
				    settings_stale = true;
				    p.pool->set_shared(p.shared);
				    p.pool->set_costs(R::costs_for(sound));
				    p.pool->set_fade_samples(static_cast<float>(context.max_block)); // a fade is the host's block
			    }
		    },
		    pool);
		dirty = false;
	}
	template <class Layer>
	void rebuild_if_dirty(const Layer& layer, std::span<const float> values,
	                      const modern::audio::rows::RowContext& context) {
		if (dirty) {
			rebuild_shared(layer, values, context);
		}
	}
	/// @brief Renders a block of layer @p l and adds every part into @p left and @p right, as it renders: the matrix's
	/// layer pass and layer LFOs first, then each part's pass as the pool asks for its controls; a part's level and
	/// pan, modulated, are its mix gains.
	void render(uint32_t n, const LayerValues& values, std::size_t l, const modern::audio::rows::RowContext& context,
	            const NoteMap& notes, const matrix::Clock& clock, std::span<float> left, std::span<float> right) {
		std::visit(
		    [&]<class P>(P& p) {
			    if constexpr (!std::same_as<P, std::monostate>) {
				    using R = P::Row;
				    const Pass pass = layer_pass(n, values, l, context, clock, p.pool->held_parts(), notes);
				    // New parts start from the amp program the layer's own values make
				    const AmpMode base_mode = amp_mode_at(program.pooled >= 0 ? pass.depths[program.pooled_slot] : 0.f);
				    std::array<float, 5> base_params{};
				    std::copy_n(pass.bases.begin() + static_cast<std::ptrdiff_t>(row_count + 7), 5,
					            base_params.begin());
				    const std::array<uint32_t, 4> env1 = env_stamp(envelopes[0]);
				    if (settings_stale || amp_base_mode != base_mode
				        || std::bit_cast<std::array<uint32_t, 5>>(base_params)
				               != std::bit_cast<std::array<uint32_t, 5>>(amp_base_params)
				        || amp_base_stamp != env1) {
					    p.pool->set_settings(
					        R::settings_for(p.sound, amp_program(base_mode, base_params, context), context));
					    amp_base_params = base_params;
					    amp_base_stamp = env1;
					    settings_stale = false;
					    amp_base_mode = base_mode;
				    }
				    std::size_t num_resting = 0;
				    std::size_t num_sounding = 0;
				    // The newest sounding part this block (the highest steal order), as the banks render
				    bool newest_seen = false;
				    uint32_t newest = 0;
				    if (view != nullptr) {
					    view->kind = R::kViewKind;
					    view->layer = static_cast<uint8_t>(l);
					    view->param_count = static_cast<uint16_t>(R::params().size());
				    }
				    p.pool->render_into(
				        n,
				        // A bank's parts at once: their pass over the bank's lanes, then the row's controls over them
				        [&](const auto& parts, auto& blocks, auto& state, auto settings) {
					        constexpr std::size_t kN = std::tuple_size_v<std::remove_cvref_t<decltype(parts)>>;
					        const std::array<LaneInput, kN> lanes = lane_inputs(parts, notes, p.pool);
					        // A part starting inside the block runs alone (a lane of its own) for its rest
					        const uint32_t samples =
					            kN == 1 && parts[0] != nullptr && parts[0]->entering && parts[0]->entry < n
							        ? n - parts[0]->entry
							        : n;
					        using V = std::remove_cvref_t<decltype(state.mix)>;
					        // Written for the program's destinations, read for no others: no value-initialisation
					        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-member-init): part_pass writes what is read
					        std::array<V, matrix::kMaxDestinations> modulated;
					        part_pass(pass, std::span<const LaneInput, kN>{lanes}, state, samples, context, clock,
							          modulated);
					        // The row's values by id, as V: the layer's, each part destination's modulated
					        // Written for the row's params, read for no others
					        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-member-init): the loop below writes what is
					        // read
					        std::array<V, modern::state::kMaxRowParams> row;
					        for (std::size_t id = 0; id < R::params().size(); ++id) {
						        row[id] = V{values.row[l][id]};
					        }
					        for (std::size_t d = 0; d < row_count; ++d) {
						        row[program.dests[d].id] = modulated[d];
					        }
					        if (view != nullptr) {
						        report_newest(parts, row, R::params().size(), newest_seen, newest);
					        }
					        std::array<modern::audio::rows::PartInput, kN> inputs{};
					        for (std::size_t k = 0; k < kN; ++k) {
						        inputs[k] = lanes[k].input;
						        if (parts[k] != nullptr) {
							        hand_amp<R>(p.sound, parts[k]->released, state, k, modulated, context, settings[k]);
							        note_ending(*parts[k], state, k, num_resting, num_sounding);
						        }
					        }
					        R::template controls<V>(p.shared, std::span<const V>{row},
							                        std::span<const modern::audio::rows::PartInput, kN>{inputs},
							                        context, blocks);
					        for (std::size_t k = 0; k < kN; ++k) {
						        if (parts[k] == nullptr) {
							        put_lane(blocks, k, typename R::Blocks{}); // an empty lane stays silent
						        }
					        }
				        },
				        [&](const auto& parts, const auto& state) {
					        constexpr std::size_t kN = std::tuple_size_v<std::remove_cvref_t<decltype(parts)>>;
					        std::array<instruments::modern::audio::pool::StereoGain, kN> out{};
					        for (std::size_t k = 0; k < kN; ++k) {
						        const float level = dsp::lane_of(state.mix, k);
						        const float pan = dsp::lane_of(state.pan, k);
						        out[k] = {.left = level * std::min(1.f, 1.f - pan),
								          .right = level * std::min(1.f, 1.f + pan)};
					        }
					        return out;
				        },
				        left, right);
				    if (view != nullptr) {
					    age_view<R>(n, newest_seen, newest, context);
				    }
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

	/// The note inputs of a bank's parts (null: an empty lane).
	template <class Parts, class Pool>
	[[nodiscard]] static auto lane_inputs(const Parts& parts, const NoteMap& notes, const Pool* pool) {
		std::array<LaneInput, std::tuple_size_v<Parts>> lanes{};
		for (std::size_t k = 0; k < parts.size(); ++k) {
			if (parts[k] == nullptr) {
				continue;
			}
			const auto& part = *parts[k];
			lanes[k] = {.input = {.on = part.on,
			                      .released = part.released,
			                      .release_at = part.release_due ? part.release_at : 0},
			            .voice = part.voice};
			if (const Note* note = notes.find(pool, part.voice)) {
				lanes[k].input.tuning = note->tuning;
				lanes[k].input.brightness = note->brightness;
				lanes[k].input.pressure = note->pressure;
			}
		}
		return lanes;
	}
	/// Notes lane @p k 's part, held by block-rate envelopes on its gain, as resting (they all rest after its note) or
	/// still sounding.
	template <class Part, class V>
	void note_ending(const Part& part, const PartModT<V>& state, std::size_t k, std::size_t& num_resting,
	                 std::size_t& num_sounding) {
		if (static_cast<AmpMode>(static_cast<int>(dsp::lane_of(state.amp_mode, k))) != AmpMode::Hold) {
			return;
		}
		const bool done = part.released && gain_envelopes_rest(state, k);
		auto& list = done ? resting : sounding;
		std::size_t& count = done ? num_resting : num_sounding;
		if (count < list.size()) {
			list[count++] = part.voice;
		}
	}

	/// The amp mode a part whose pool cable has depth @p depth runs: ENV 1's program at depth 1; else a hold while any
	/// envelope (ENV 1 too, then the evaluator's) is on the gain; else a gate.
	[[nodiscard]] AmpMode amp_mode_at(float depth) const {
		if (program.pooled >= 0 && depth == 1.f) {
			return AmpMode::Pooled;
		}
		return program.gain_envs != 0 || program.pooled >= 0 ? AmpMode::Hold : AmpMode::Gate;
	}
	/// The amp stage's program for @p mode, from ENV 1's five params for ENV 1's.
	[[nodiscard]] dsp::fp::Program amp_program(AmpMode mode, std::span<const float, 5> env1,
	                                           const modern::audio::rows::RowContext& context) const {
		if (mode == AmpMode::Pooled) {
			return env_program_from(0, env1, context);
		}
		dsp::fp::Program p;
		for (dsp::fp::Segment<float>& g : p.segments) {
			g = dsp::fp::hold_segment(1.f);
		}
		if (mode == AmpMode::Gate) {
			p.segments[3] = dsp::fp::segment(0.f, static_cast<float>(context.max_block), 0.f, dsp::fp::kOff);
			p.release = 3.f;
		}
		return p;
	}
	/// Hands lane @p k 's pool lane the amp program its mode now asks for, when it differs from the one it runs: ENV
	/// 1's own, rebuilt when its params or settings change (a knob, an LFO, velocity onto attack reach a held note); a
	/// hold or a gate when the mode changes. A released part entering ENV 1's program or a gate is released again.
	template <class R, class V, class Settings>
	void hand_amp(const R::Sound& sound, bool released, PartModT<V>& state, std::size_t k,
	              const std::array<V, matrix::kMaxDestinations>& modulated,
	              const modern::audio::rows::RowContext& context, Settings& settings) const {
		const AmpMode mode = amp_mode_at(dsp::lane_of(state.amp_depth, k));
		const auto was = static_cast<AmpMode>(static_cast<int>(dsp::lane_of(state.amp_mode, k)));
		dsp::put_lane(state.amp_mode, k, static_cast<float>(std::to_underlying(mode)));
		std::array<float, 5> env1{};
		for (std::size_t j = 0; j < 5; ++j) {
			env1[j] = dsp::lane_of(modulated[row_count + 7 + j], k);
		}
		if (mode == AmpMode::Pooled) {
			const std::array<uint32_t, 4> stamp = env_stamp(envelopes[0]);
			bool same = was == mode && holds_stamp(state.amp_stamp, k, stamp);
			for (std::size_t j = 0; j < 5; ++j) {
				same = same
				       && std::bit_cast<uint32_t>(env1[j])
				              == std::bit_cast<uint32_t>(dsp::lane_of(state.amp_params[j], k));
				dsp::put_lane(state.amp_params[j], k, env1[j]);
			}
			set_stamp(state.amp_stamp, k, stamp);
			if (same) {
				return;
			}
		}
		else if (was == mode) {
			return;
		}
		settings.settings = R::settings_for(sound, amp_program(mode, env1, context), context);
		settings.changed = true;
		settings.release = released && was != AmpMode::None && was != mode && mode != AmpMode::Hold;
	}
	/// Whether every envelope on lane @p k 's gain the evaluator applies rests (ENV 1's block copy too, when its pool
	/// cable is not at depth 1): a part one released and done, a layer one done.
	template <class V>
	[[nodiscard]] bool gain_envelopes_rest(const PartModT<V>& state, std::size_t k) const {
		const uint32_t envs = program.gain_envs | (program.pooled >= 0 ? 1U : 0U);
		for (std::size_t e = 0; e < 4; ++e) {
			if ((envs & (1U << e)) == 0) {
				continue;
			}
			const bool part = envelopes[e].scope == matrix::ModScope::Part;
			if (!(part ? dsp::fp::env_resting(state.envs[e], k) : dsp::fp::env_resting(layer_mod->envs, e))) {
				return false;
			}
		}
		return true;
	}
	/// Lane @p k of @p blocks (a bank's, over V) set to one part's @p one.
	template <class Blocks, class One>
	static void put_lane(Blocks& blocks, std::size_t k, const One& one) {
		if constexpr (std::same_as<Blocks, One>) {
			blocks = one;
		}
		else {
			[&]<std::size_t... I>(std::index_sequence<I...>) {
				(dsp::set_lane(std::get<I>(blocks), k, std::get<I>(one)), ...);
			}(std::make_index_sequence<std::tuple_size_v<One>>{});
		}
	}

	/// Whether a cable reads LFO @p k: one no cable reads is neither started nor moved on.
	[[nodiscard]] bool reads_lfo(std::size_t k) const {
		return program.reads(static_cast<matrix::Source>(std::to_underlying(matrix::Source::Lfo1) + k));
	}
	/// Whether layer envelope @p k runs: a layer-wide one a cable reads.
	[[nodiscard]] bool layer_envelope_runs(std::size_t k) const {
		return envelopes[k].scope == matrix::ModScope::Layer && reads_env(k);
	}
	/// Whether a cable reads envelope @p k: one no cable reads is neither started nor moved on.
	[[nodiscard]] bool reads_env(std::size_t k) const {
		return program.reads(static_cast<matrix::Source>(std::to_underlying(matrix::Source::Env1) + k));
	}
	/// Envelope @p k 's program from its params in @p values (by destination).
	[[nodiscard]] dsp::fp::Program env_program_of(std::size_t k, std::span<const float> values,
	                                              const modern::audio::rows::RowContext& context) const {
		return env_program_from(k, values.subspan(row_count + 7 + (5 * k), 5), context);
	}
	/// Envelope @p k 's program from its five params (attack, hold, decay, sustain, release).
	[[nodiscard]] dsp::fp::Program env_program_from(std::size_t k, std::span<const float> five,
	                                                const modern::audio::rows::RowContext& context) const {
		return matrix::env_program(
		    envelopes[k],
		    {.attack = five[0], .hold = five[1], .decay = five[2], .sustain = five[3], .release = five[4]},
		    context.sample_rate);
	}

	/// What a block's part passes share: the destinations' bases, the depth slots, the layer's sources.
	struct Pass {
		std::array<float, matrix::kMaxDestinations> bases{};
		std::array<float, matrix::kDepthSlots> depths{};
		matrix::Sources sources{};
		matrix::Clock next{}; ///< The clock at the next block's first sample.
	};

	/// The layer pass: bases (each value plus the host's modulation), the layer LFOs started or restarted and read, the
	/// layer destinations evaluated, the layer LFOs advanced at their (modulated) rates.
	[[nodiscard]] Pass layer_pass(uint32_t n, const LayerValues& values, std::size_t l,
	                              const modern::audio::rows::RowContext& context, const matrix::Clock& clock,
	                              std::size_t held, const NoteMap& notes) {
		Pass pass;
		// The layer's note sources, in semitones / 127: a depth-1 cable onto a 0–127 param gives the note
		pass.sources[std::to_underlying(matrix::Source::LastNote)] = notes.last_note(l) / 127.f;
		pass.sources[std::to_underlying(matrix::Source::LowestHeldNote)] = notes.lowest_held(l) / 127.f;
		for (std::size_t d = 0; d < program.num_dests; ++d) {
			const matrix::Destination& dest = program.dests[d];
			const float v = dest.id < modern::state::kMaxRowParams
			                    ? values.row[l][dest.id] + values.row_mod[l][dest.id]
			                    : values.own[l][dest.id - modern::state::kLevelParam]
			                          + values.own_mod[l][dest.id - modern::state::kLevelParam];
			pass.bases[d] = std::clamp(v, dest.space.min, dest.space.max);
		}
		// The host's modulation reaches the depths and macros as it reaches every param: a knob moved
		for (std::size_t k = 0; k < matrix::kDepthSlots; ++k) {
			pass.depths[k] = std::clamp(values.own[l][2 + k] + values.own_mod[l][2 + k], -1.f, 1.f);
		}
		for (std::size_t k = 0; k < 4; ++k) {
			pass.sources[std::to_underlying(matrix::Source::Macro1) + k] =
			    std::clamp(values.own[l][18 + k] + values.own_mod[l][18 + k], 0.f, 1.f);
		}
		LayerMod& mod = *layer_mod;
		bool any_layer_lfo = false;
		for (std::size_t k = 0; k < 4; ++k) {
			const matrix::LfoSettings& lfo = lfos[k];
			if (lfo.scope != matrix::ModScope::Layer || !reads_lfo(k)) {
				continue;
			}
			any_layer_lfo = true;
			if (!mod.started[k] || !(mod.kinds[k] == lfo)
			    || (note_started && lfo.trigger == matrix::LfoTrigger::Note)) {
				const uint32_t seed =
				    matrix::hash32(static_cast<uint32_t>((l << 8U) | k) ^ (++mod.restarts * 0x9E3779B9U));
				matrix::lfo_start(lfo, mod.lfos, seed, clock, k);
				mod.kinds[k] = lfo;
				mod.started[k] = true;
			}
		}
		if (any_layer_lfo) {
			const std::array<float, 4> v = matrix::lfo_values(lfos, mod.lfos);
			for (std::size_t k = 0; k < 4; ++k) {
				if (lfos[k].scope == matrix::ModScope::Layer && reads_lfo(k)) {
					pass.sources[std::to_underlying(matrix::Source::Lfo1) + k] = v[k];
				}
			}
		}
		layer_envelopes(mod, pass, n, held, context);
		note_started = false;
		slot_sources = pass.sources;
		slot_depths = pass.depths;
		layer_values = pass.bases;
		matrix::evaluate(program, matrix::ModScope::Layer, pass.sources, pass.depths, pass.bases, layer_values);
		std::copy_n(layer_values.begin() + static_cast<std::ptrdiff_t>(row_count + 7), mod.env_values.size(),
		            mod.env_values.begin());
		mod.env_values_known = true;
		pass.next = clock;
		if (clock.beat_valid && clock.playing) {
			pass.next.beat += (static_cast<double>(n) * static_cast<double>(clock.tempo))
			                  / (60.0 * static_cast<double>(context.sample_rate));
		}
		for (std::size_t k = 0; k < 4; ++k) {
			if (lfos[k].scope == matrix::ModScope::Layer && reads_lfo(k)) {
				const float hz = matrix::lfo_hz(lfos[k], layer_values[row_count + 2 + k], clock);
				matrix::lfo_advance(lfos[k], mod.lfos, hz, n, context.sample_rate, pass.next, k);
			}
		}
		return pass;
	}

	/// The layer envelopes over a block, from the params of the last pass (a new one's from the bases): one opens with
	/// the layer's first held note, and with each new note unless legato, and releases when no note is held. Their
	/// levels at the block's end are their sources.
	void layer_envelopes(LayerMod& mod, Pass& pass, uint32_t n, std::size_t held,
	                     const modern::audio::rows::RowContext& context) {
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
			const matrix::EnvSettings& env = envelopes[k];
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
				pass.sources[std::to_underlying(matrix::Source::Env1) + k] = mod.envs.level.get(k);
			}
		}
	}

	/// A bank's part pass over its lanes (V: f32 for one part, a Pack for a bank's): a lane whose part is new starts
	/// afresh; the note's sources per lane, the layer's for every lane; the part LFOs and envelopes stepped as banks;
	/// the part destinations evaluated over the layer pass's values into @p modulated; what later blocks read kept in
	/// @p state.
	template <class V, std::size_t N>
	void part_pass(const Pass& pass, std::span<const LaneInput, N> lanes, PartModT<V>& state, uint32_t n,
	               const modern::audio::rows::RowContext& context, const matrix::Clock& clock,
	               std::array<V, matrix::kMaxDestinations>& modulated) const {
		// The pool starts a new part's state value-initialised and moves it with its part: a lane not yet started is a
		// new part's
		std::array<bool, N> fresh{};
		for (std::size_t k = 0; k < N; ++k) {
			fresh[k] = lanes[k].voice != 0 && dsp::lane_of(state.started, k) == 0.f;
			if (fresh[k]) {
				dsp::put_lane(state.started, k, 1.f);
			}
		}
		matrix::SourcesT<V> sources = note_sources<V>(pass, lanes);
		start_part_lfos(lanes, state, clock, sources);
		part_envelopes(state, lanes, fresh, n, context, sources,
		               program.pooled >= 0 && pass.depths[program.pooled_slot] == 1.f);
		for (std::size_t d = 0; d < program.num_dests; ++d) {
			modulated[d] = V{layer_values[d]};
		}
		matrix::evaluate_lanes<V>(program, matrix::ModScope::Part, sources, pass.depths, pass.bases, modulated,
		                          &state.amp_depth);
		// What later blocks read: the mix, the envelopes' params
		state.mix = modulated[row_count] * modulated[row_count + 6];
		state.pan = modulated[row_count + 1];
		for (std::size_t j = 0; j < 20; ++j) {
			state.env_params[j] = modulated[row_count + 7 + j];
		}
		advance_part_lfos(lanes, state, modulated, n, context, pass.next, clock);
	}
	/// The sources of a bank's lanes: the layer's in every lane, the note's own per lane.
	template <class V, std::size_t N>
	[[nodiscard]] static matrix::SourcesT<V> note_sources(const Pass& pass, std::span<const LaneInput, N> lanes) {
		matrix::SourcesT<V> sources{};
		for (std::size_t s = 0; s < matrix::kSourceCount; ++s) {
			sources[s] = V{pass.sources[s]};
		}
		const auto at = [&](matrix::Source s) -> V& { return sources[std::to_underlying(s)]; };
		for (std::size_t k = 0; k < N; ++k) {
			const modern::audio::rows::PartInput& input = lanes[k].input;
			const instruments::modern::audio::pool::NoteOn& on = input.on;
			const uint32_t voice = lanes[k].voice;
			dsp::put_lane(at(matrix::Source::Velocity), k, on.velocity);
			dsp::put_lane(at(matrix::Source::Note), k, std::clamp((on.note - 60.f) / 64.f, -1.f, 1.f));
			dsp::put_lane(at(matrix::Source::MpeX), k, std::clamp(input.tuning / 48.f, -1.f, 1.f));
			dsp::put_lane(at(matrix::Source::MpeY), k, input.brightness);
			dsp::put_lane(at(matrix::Source::MpeZ), k, input.pressure);
			dsp::put_lane(at(matrix::Source::Random), k,
			              matrix::draw(matrix::hash32((voice * 0x9E3779B9U) ^ on.unison_part), 0));
			dsp::put_lane(at(matrix::Source::Unison), k,
			              on.unison_count > 1
			                  ? ((2.f * static_cast<float>(on.unison_part)) / static_cast<float>(on.unison_count - 1))
			                        - 1.f
							  : 0.f);
		}
		return sources;
	}
	/// The part LFOs of a bank's lanes (LFO k of every lane in one bank) read into @p sources, each lane started the
	/// first block a cable reads it and again when its kind changes.
	template <class V, std::size_t N>
	void start_part_lfos(std::span<const LaneInput, N> lanes, PartModT<V>& state, const matrix::Clock& clock,
	                     matrix::SourcesT<V>& sources) const {
		for (std::size_t e = 0; e < 4; ++e) {
			if (lfos[e].scope != matrix::ModScope::Part || !reads_lfo(e)) {
				continue;
			}
			const std::array<uint32_t, 3> stamp = lfo_stamp(lfos[e]);
			for (std::size_t k = 0; k < N; ++k) {
				if (lanes[k].voice == 0) {
					continue;
				}
				if (dsp::lane_of(state.lfo_started[e], k) == 0.f || !holds_stamp(state.lfo_stamp[e], k, stamp)) {
					const uint32_t seed =
					    matrix::hash32((lanes[k].voice * 0x9E3779B9U) ^ (lanes[k].input.on.unison_part << 16U)
					                   ^ (0x1F3D5B79U * (e + 1)));
					matrix::lfo_start(lfos[e], state.lfos[e], seed, clock, k);
					set_stamp(state.lfo_stamp[e], k, stamp);
					dsp::put_lane(state.lfo_started[e], k, 1.f);
				}
			}
			sources[std::to_underlying(matrix::Source::Lfo1) + e] = matrix::lfo_values(lfos[e], state.lfos[e]);
		}
	}
	/// The part LFOs of a bank's lanes on by a block of @p n at each lane's modulated rate.
	template <class V, std::size_t N>
	void advance_part_lfos(std::span<const LaneInput, N> lanes, PartModT<V>& state,
	                       const std::array<V, matrix::kMaxDestinations>& modulated, uint32_t n,
	                       const modern::audio::rows::RowContext& context, const matrix::Clock& next,
	                       const matrix::Clock& clock) const {
		for (std::size_t e = 0; e < 4; ++e) {
			if (lfos[e].scope != matrix::ModScope::Part || !reads_lfo(e)) {
				continue;
			}
			for (std::size_t k = 0; k < N; ++k) {
				if (lanes[k].voice == 0) {
					continue;
				}
				const float hz = matrix::lfo_hz(lfos[e], dsp::lane_of(modulated[row_count + 2 + e], k), clock);
				matrix::lfo_advance(lfos[e], state.lfos[e], hz, n, context.sample_rate, next, k);
			}
		}
	}
	/// A bank's part envelopes over a block (envelope k of every lane in one bank), each lane's program from its params
	/// of the last pass (a new part's the layer's): each opens with its part, and releases on its note-off's sample.
	/// Their levels at the block's end are their sources.
	template <class V, std::size_t N>
	void part_envelopes(PartModT<V>& state, std::span<const LaneInput, N> lanes, const std::array<bool, N>& fresh,
	                    uint32_t n, const modern::audio::rows::RowContext& context, matrix::SourcesT<V>& sources,
	                    bool pass_depth_one) const {
		// While the pool applies ENV 1 alone (its cable at depth 1, no other reader), its block copy is not needed
		const bool env1_pooled = program.pooled_alone && pass_depth_one;
		for (std::size_t e = 0; e < 4; ++e) {
			if (envelopes[e].scope != matrix::ModScope::Part || !reads_env(e) || (e == 0 && env1_pooled)) {
				continue;
			}
			std::array<dsp::fp::Program, N> programs{};
			std::array<int32_t, N> release_at{};
			release_at.fill(-1);
			for (std::size_t k = 0; k < N; ++k) {
				if (lanes[k].voice == 0) {
					continue;
				}
				std::array<float, 5> five{};
				for (std::size_t j = 0; j < 5; ++j) {
					five[j] = fresh[k] ? layer_values[row_count + 7 + (5 * e) + j]
					                   : dsp::lane_of(state.env_params[(5 * e) + j], k);
				}
				programs[k] = env_program_from(e, five, context);
				// A new kind runs on from the stage and phase there are, as the amp envelope does in the pool
				if (dsp::lane_of(state.env_started[e], k) == 0.f) {
					dsp::fp::env_start(programs[k], state.envs[e], k);
					dsp::put_lane(state.env_started[e], k, 1.f);
				}
				const modern::audio::rows::PartInput& input = lanes[k].input;
				if (input.released && !dsp::fp::env_released(state.envs[e], k)) {
					release_at[k] = static_cast<int32_t>(input.release_at);
				}
			}
			dsp::fp::env_advance<V>(programs, state.envs[e], n, release_at);
			sources[std::to_underlying(matrix::Source::Env1) + e] = state.envs[e].level;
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
	modern::state::State<Rows...> state{}; ///< The state it plays (the audio tier writes its tables' views into it).
	modern::state::State<Rows...> requested{}; ///< The state as set (interaction tier only).
	std::array<LayerRun<Rows...>, modern::state::kMaxLayers> layers{};
	/// Each layer's post-sum chain, when its state names a slot; a kept slot's instance is taken from the generation
	/// this one was built from, as a kept pool is.
	std::array<std::optional<effects::SlotChain>, modern::state::kMaxLayers> chains{};
	/// Where build keeps a layer's matrix while the layer takes its pool (interaction tier): a LayerRun is kilobytes,
	/// too many for the stack.
	LayerRun<Rows...> matrix_scratch_{};
	std::size_t layer_count = 0;
	int source = -1; ///< The generation it was built from (its inherited pools' source), or −1.
	std::atomic<Phase> phase{Phase::Free};

	/// @brief Builds this generation for @p s (interaction tier): each layer keeps the pool of generation @p from_index
	/// (@p from) where its row and polyphony are unchanged (marking that layer of @p from handed on), else gets a new
	/// pool from @p host.
	/// @details @p from may be playing: only what the interaction tier owns is read from it (which pool, its memory,
	/// its polyphony); the audio tier's own fields (the Shared it last set, dirty marks, views) start afresh here.
	/// @return false, with nothing kept or allocated, when memory runs out.
	template <class H>
	bool build(const modern::state::State<Rows...>& s, Generation* from, int from_index, H& host,
	           const SlotHost* fx = nullptr) {
		// The sample rate a built-in's request names its read rate by (the slot host's activation carries it)
		const float sample_rate = fx != nullptr ? fx->activate.sample_rate : 44100.f;
		state = s;
		requested = s;
		layer_count = std::clamp<std::size_t>(s.layer_count, 1, modern::state::kMaxLayers);
		source = from != nullptr ? from_index : -1;
		for (std::size_t l = 0; l < layer_count; ++l) {
			bool ok = true;
			with_row<Rows...>(s.layers[l].engine.index(),
			                  [&]<class R> { ok = layers[l].template set_matrix<R>(s.layers[l]); });
			if (!ok) {
				for (LayerRun<Rows...>& run : layers) {
					reset_run(run);
				}
				return false; // cables the matrix refuses: nothing allocated
			}
		}
		for (std::size_t l = 0; l < layer_count; ++l) {
			const auto& layer = s.layers[l];
			const std::size_t row = layer.engine.index();
			const uint8_t polyphony = std::clamp<uint8_t>(layer.polyphony, 1, modern::state::kMaxPolyphony);
			const bool same_row = from != nullptr && l < from->layer_count && from->layers[l].pool.index() == row + 1;
			LayerRun<Rows...>& matrix = matrix_scratch_;
			keep_matrix(matrix, layers[l]);
			std::size_t line_bytes = 0;
			with_row<Rows...>(row,
			                  [&]<class R> { line_bytes = R::line_bytes(std::get<typename R::Sound>(layer.engine)); });
			if (same_row && from->layers[l].polyphony == polyphony && from->layers[l].line_bytes == line_bytes) {
				inherit(l, from->layers[l]);
				keep_matrix(layers[l], matrix);
				lease(l, host, sample_rate);
				continue;
			}
			bool made = false;
			with_row<Rows...>(row, [&]<class R> { made = make_pool<R>(l, layer, polyphony, host); });
			if (!made) {
				unwind(from, host);
				return false;
			}
			keep_matrix(layers[l], matrix);
			lease(l, host, sample_rate);
		}
		for (std::size_t l = 0; l < layer_count; ++l) {
			const effects::ChainState& slots = s.layers[l].slots;
			const bool any = std::any_of(slots.slots.begin(),
			                             slots.slots.begin() + std::min<std::size_t>(slots.count, effects::kMaxSlots),
			                             [](const effects::SlotState& slot) { return !slot.kind.empty(); });
			if (fx == nullptr || !any) {
				continue;
			}
			effects::SlotChain* previous =
			    from != nullptr && l < from->layer_count && from->chains[l] ? &*from->chains[l] : nullptr;
			chains[l] = effects::SlotChain::build(slots, previous, fx->factory, fx->host, fx->activate);
			if (!chains[l]) {
				unwind(from, host);
				return false;
			}
		}
		return true;
	}

	/// @brief @p run takes the matrix set_matrix gave @p from: its program, LFO and envelope kinds and row count.
	/// @brief @p run back to a new LayerRun, in place: a LayerRun is kilobytes, more than a temporary on the stack
	/// should hold.
	static void reset_run(LayerRun<Rows...>& run) {
		std::destroy_at(&run);
		std::construct_at(&run);
	}

	static void keep_matrix(LayerRun<Rows...>& run, const LayerRun<Rows...>& from) {
		run.program = from.program;
		run.lfos = from.lfos;
		run.envelopes = from.envelopes;
		run.row_count = from.row_count;
		run.slot_program = from.slot_program;
		run.slot_targets = from.slot_targets;
		run.slot_target_count = from.slot_target_count;
		run.slot_sent = from.slot_sent;
	}

	/// @brief Undoes a generation the audio tier never took (interaction tier): its inherited pools go back to @p from
	/// (no longer handed on), its own pools are freed, its leases released.
	template <class H>
	void unwind(Generation* from, H& host) {
		for (std::size_t l = 0; l < chains.size(); ++l) {
			if (chains[l] && from != nullptr && from->chains[l]) {
				chains[l]->unwind(&*from->chains[l]);
			}
		}
		for (std::size_t l = 0; l < layers.size(); ++l) {
			if (layers[l].inherited && from != nullptr) {
				from->layers[l].handed_on = false;
				layers[l].memory = nullptr; // from owns it again
				layers[l].lines = nullptr;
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
				if (run.lines != nullptr) {
					host.free(run.lines);
				}
			}
			for (const plugin::ResourceHandle h : run.leases) {
				if (h != plugin::kNoResource) {
					host.release(h);
				}
			}
			reset_run(run);
		}
		for (std::optional<effects::SlotChain>& chain : chains) {
			chain.reset();
		}
		layer_count = 0;
		source = -1;
		phase.store(Phase::Free, std::memory_order_relaxed);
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
		reset_run(layers[l]);
		std::visit(
		    [&]<class P>(const P& p) {
			    if constexpr (!std::same_as<P, std::monostate>) {
				    layers[l].pool = P{.pool = p.pool, .shared = {}};
			    }
		    },
		    given.pool);
		layers[l].memory = given.memory;
		layers[l].lines = given.lines;
		layers[l].line_bytes = given.line_bytes;
		layers[l].lines_spilled = given.lines_spilled;
		layers[l].polyphony = given.polyphony;
		layers[l].layer_mod = given.layer_mod;
		layers[l].inherited = true;
		given.handed_on = true;
	}

	/// Leases layer @p l's tables: each oscillator its row reads one for, by the layer's path for it; the sound reads
	/// none until the view arrives.
	template <class H>
	void lease(std::size_t l, H& host, float sample_rate) {
		auto& layer = state.layers[l];
		with_row<Rows...>(layer.engine.index(), [&]<class R> {
			auto& sound = std::get<typename R::Sound>(layer.engine);
			for (std::size_t k = 0; k < layers[l].leases.size(); ++k) {
				R::set_table(sound, k, nullptr);
				if (R::reads_table(sound, k) && !layer.wavetables[k].empty()) {
					const auto rate = static_cast<uint32_t>(sample_rate) * R::table_rate(sound, k);
					layers[l].leases[k] = host.request(R::table_kind(sound, k),
					                                   detail::lease_path(layer.wavetables[k].view(), rate).view());
				}
			}
		});
	}

	template <class R, class Layer, class H>
	bool make_pool(std::size_t l, const Layer& layer, uint8_t polyphony, H& host) {
		using Pool = RowPool<R>::Pool;
		constexpr std::size_t kAlign = std::max(alignof(Pool), Pool::kStorageAlign);
		constexpr std::size_t kHead = (sizeof(Pool) + kAlign - 1) / kAlign * kAlign;
		static_assert(alignof(LayerMod) <= kAlign);
		const std::size_t storage = Pool::storage_bytes(polyphony);
		const std::size_t mod_at = kHead + ((storage + alignof(LayerMod) - 1) / alignof(LayerMod) * alignof(LayerMod));
		const std::size_t bytes = mod_at + sizeof(LayerMod);
		void* memory = host.allocate(bytes, kAlign, plugin::Placement::Fast);
		if (memory == nullptr) {
			return false;
		}
		auto* base = static_cast<std::byte*>(memory);
		const auto& sound = std::get<typename R::Sound>(layer.engine);
		// The allocation is raw bytes from the host: the pool object is made at its head, its storage after.
		Pool* pool = std::construct_at(static_cast<Pool*>(memory), std::span<std::byte>{base + kHead, storage},
		                               polyphony, R::costs_for(sound));
		// The slots' lines, for an engine that keeps a line per voice: memory class R (Render), or Large when R has no
		// room, the whole pool's together and counted. Each slot's region is a cache line past its bytes, rounded, so
		// consecutive slots sit in different cache sets.
		const std::size_t line_bytes = R::line_bytes(sound);
		void* lines = nullptr;
		bool spilled = false;
		if (line_bytes != 0) {
			constexpr std::size_t kLine = 32;
			const std::size_t stride = (((line_bytes + kLine - 1) / kLine) * kLine) + kLine;
			const std::size_t slots = pool->capacity() * stride; // a multiple of kLine: the scratch follows aligned
			const std::size_t total = slots + (instruments::modern::audio::pool::kLineScratchFloats * sizeof(float));
			lines = host.allocate(total, kLine, plugin::Placement::Render);
			if (lines == nullptr) {
				lines = host.allocate(total, kLine, plugin::Placement::Large);
				spilled = true;
			}
			if (lines == nullptr) {
				std::destroy_at(pool);
				host.free(memory);
				return false;
			}
			if constexpr (requires { host.note_spill(l, total); }) {
				if (spilled) {
					host.note_spill(l, total); // the host logs it or puts it in its memory report: never silent
				}
			}
			auto* line_base = static_cast<std::byte*>(lines);
			pool->set_lines({.base = line_base,
			                 .stride = stride,
			                 .scratch = reinterpret_cast<float*>(line_base + slots)}); // NOLINT(*-reinterpret-cast)
		}
		reset_run(layers[l]);
		layers[l].pool = RowPool<R>{.pool = pool, .shared = {}};
		layers[l].memory = memory;
		layers[l].lines = lines;
		layers[l].line_bytes = line_bytes;
		layers[l].lines_spilled = spilled;
		layers[l].polyphony = polyphony;
		// NOLINTNEXTLINE(*-reinterpret-cast): raw host bytes
		layers[l].layer_mod = std::construct_at(reinterpret_cast<LayerMod*>(base + mod_at));
		return true;
	}
};

} // namespace deluge::instruments::modern::audio::layers
