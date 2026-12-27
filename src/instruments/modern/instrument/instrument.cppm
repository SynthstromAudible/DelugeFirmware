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

#include "effects/kinds/kinds.h"
#include "effects/slot_chain.h"
#include "effects/slot_state.h"
#include "plugin/clap/effect_host.h"
#include "plugin/events.h"
#include "plugin/instrument.h"
#include "plugin/plugin.h"
#include "plugin/types/activate.h"
#include "plugin/types/cull_kind.h"
#include "plugin/types/engine_view.h"
#include "plugin/types/float_param.h"
#include "plugin/types/param.h"
#include "plugin/types/param_mapping.h"
#include "plugin/types/plugin_id.h"
#include "serialization/value.h"
#include <climits>

/// @file
/// @brief The modern instrument: layers of engine rows, each playing its voices in a pool the instrument
/// allocates by the layer's polyphony, behind the instrument interface.
export module deluge.instruments.modern.instrument:instrument;

import std.compat;
import deluge.base.numeric.int_limits;
import deluge.instruments.modern.audio.layers;
import deluge.instruments.modern.audio.matrix;
import deluge.instruments.modern.audio.pool;
import deluge.instruments.modern.audio.rows;
import deluge.instruments.modern.codec;
import deluge.instruments.modern.state;

namespace deluge::instruments::modern::instrument {

namespace matrix = instruments::modern::audio::matrix;

} // namespace deluge::instruments::modern::instrument

export namespace deluge::instruments::modern::instrument {

/// @brief The modern instrument's plugin id (its saves name it, so it keeps its first value).
inline constexpr plugin::PluginId kModernInstrument{"deluge.float-instrument"};

/// @brief The modern instrument over host H and engine rows Rows.
/// @details **Tiers.** activate, deactivate and set_state run on the interaction tier and allocate through the host;
/// set_state builds the next generation (its pools and leases, spec §3.5) and hands it to the audio tier, which takes
/// it at its next block edge. process runs on the audio tier: the generation it replaced renders that block with its
/// voices faded and is then retired, and the interaction tier frees it at its next call. **Params** are values by
/// id: a layer's row params are the row's ids plus `layer << kLayerShift`; its level and pan are kLevelParam and
/// kPanParam plus the same; its slots' params slot_param_id(slot id, index) plus the same. **Events** inside a block
/// act at its edge. **Slots.** A layer whose state names slots renders its voices into a layer buffer, runs its chain
/// of CLAP effects over it in place (their params handed each block from the slot program, LastNote and
/// LowestHeldNote among its sources) and adds it to the output; the instrument is its effects' host, their memory
/// its host's. A layer without slots renders straight into the output.
template <plugin::instrument_host H, class... Rows>
class Instrument {
	static_assert((modern::audio::rows::engine_row<Rows> && ...));
	using Gen = modern::audio::layers::Generation<Rows...>;

public:
	using State = modern::state::State<Rows...>;

	static constexpr plugin::PluginDescriptor descriptor() {
		return {.id = kModernInstrument, .version = 1, .kind = plugin::PluginKind::Instrument};
	}
	static serialization::Value encode(const State& state, const plugin::CodecContext& /*context*/) {
		return modern::codec::encode_state<Rows...>(state);
	}
	static std::expected<void, plugin::StateError> decode(const serialization::Value& value, State& out,
	                                                      const plugin::CodecContext& /*context*/) {
		return modern::codec::decode_state<Rows...>(value, out);
	}

	/// @return Layer 0's params: its row's (the first row's), then its own (kLayerParams: level, pan, depth slots,
	/// macros, LFO rates); another layer's are the same ids plus `layer << kLayerShift`. Then every layer's slot
	/// params, as the state last set names them, each at slot_param_id(slot id, index) plus its layer's.
	[[nodiscard]] std::span<const plugin::FloatParam> params() const {
		return {published_.params.data(), published_.count};
	}

	Instrument() {
		for (auto& layer : pending_settings_) {
			for (std::atomic<uint32_t>& v : layer) {
				v.store(kNoSetting, std::memory_order_relaxed);
			}
		}
		reset_values();
		publish(state_);
	}
	Instrument(const Instrument&) = delete;
	Instrument& operator=(const Instrument&) = delete;
	Instrument(Instrument&&) = delete;
	Instrument& operator=(Instrument&&) = delete;
	/// @brief Deactivates first when still active, so its slots go before the host they free their memory through.
	~Instrument() { deactivate(); }

	/// @return A param's value as last set (interaction tier).
	[[nodiscard]] float value(plugin::ParamId id) const {
		const uint32_t layer = id.value >> modern::state::kLayerShift;
		const uint32_t local = id.value & ((1U << modern::state::kLayerShift) - 1);
		if (layer >= modern::state::kMaxLayers) {
			return 0.f;
		}
		if (modern::audio::layers::layer_param(local)) {
			return shown_own_[layer][local - modern::state::kLevelParam].load(std::memory_order_relaxed);
		}
		if (modern::audio::layers::slot_param(local)) {
			// By the slot's id, as the values are kept: right between a reorder and the block that takes it
			const auto slot_id =
			    static_cast<effects::SlotId>((local - modern::state::kSlotParam) / modern::state::kSlotParamStride);
			for (std::size_t k = 0; k < effects::kMaxSlots; ++k) {
				if (shown_slot_id_[layer][k].load(std::memory_order_relaxed) == slot_id) {
					return shown_slot_[layer][k][(local - modern::state::kSlotParam) % modern::state::kSlotParamStride]
					    .load(std::memory_order_relaxed);
				}
			}
			const std::optional<modern::audio::layers::SlotParamAt> at =
			    modern::audio::layers::find_slot_param(state_.layers[layer].slots, local);
			return at ? effects::kinds::kind_params(state_.layers[layer].slots.slots[at->position].kind)[at->param]
			                .default_value
			          : 0.f;
		}
		return local < modern::state::kMaxRowParams ? shown_[layer][local].load(std::memory_order_relaxed) : 0.f;
	}
	/// @return Layer @p layer's playing chain, or null: for specs and benches that look inside.
	[[nodiscard]] effects::SlotChain* slot_chain(std::size_t layer) {
		if (current_ < 0 || layer >= modern::state::kMaxLayers) {
			return nullptr;
		}
		std::optional<effects::SlotChain>& chain = gens_[static_cast<std::size_t>(current_)].chains[layer];
		return chain ? &*chain : nullptr;
	}
	/// @return The state last set.
	[[nodiscard]] const State& state() const { return state_; }
	/// @return Whether layer @p layer's per-voice lines, in the state last set, spilled from on-chip SRAM (memory class
	/// R) to SDRAM: counted, for the memory report and the specs.
	[[nodiscard]] bool lines_spilled(std::size_t layer) const {
		if (latest_ < 0 || layer >= modern::state::kMaxLayers) {
			return false;
		}
		return gens_[static_cast<std::size_t>(latest_)].layers[layer].lines_spilled;
	}

	bool activate(const plugin::Activate& activate, H& host) {
		if (activate.max_block > kMaxBlock) {
			return false;
		}
		(Rows::prepare(), ...);
		host_ = &host;
		context_ =
		    modern::audio::rows::RowContext{.sample_rate = activate.sample_rate, .max_block = activate.max_block};
		frames_ = activate.max_block;
		effect_host_.emplace(host);
		slot_host_ = {.host = effect_host_->host(),
		              .factory = &effects::kinds::create_kind,
		              .activate = {.sample_rate = activate.sample_rate, .max_block = activate.max_block}};
		Gen& g = gens_[0];
		if (!g.build(state_, nullptr, -1, host, &slot_host_)) {
			effect_host_.reset();
			host_ = nullptr;
			return false;
		}
		g.phase.store(modern::audio::layers::Phase::Current, std::memory_order_relaxed);
		current_ = 0;
		latest_ = 0;
		start_layers(g);
		return true;
	}

	void deactivate() {
		if (host_ == nullptr) {
			return;
		}
		pending_.store(-1, std::memory_order_relaxed);
		for (Gen& g : gens_) {
			if (g.phase.load(std::memory_order_relaxed) != modern::audio::layers::Phase::Free) {
				g.free(*host_);
			}
		}
		current_ = -1;
		fading_ = -1;
		latest_ = -1;
		notes_ = modern::audio::layers::NoteMap{};
		effect_host_.reset();
		chain_status_.fill(plugin::Status::Sleep);
		host_ = nullptr;
	}

	/// @return false (the state unchanged) when the memory the state needs is not there.
	/// @details A cable onto a slot param the state's own slots do not have is dropped. A slot whose kind changed
	/// starts at its new kind's defaults; the edit that changes a kind (with_slot_kind) drops the cables onto the old
	/// one.
	bool set_state(const State& next) {
		if (!applying_settings_) {
			// A state the host sets wins over the setting edits taken before it (apply_settings drops them)
			state_serial_.fetch_add(1, std::memory_order_acq_rel);
		}
		const State state = without_unresolved_slot_cables(next);
		// Cables the matrix refuses are refused before anything changes: the state, a pending generation, memory
		if (!modern::codec::matrix_takes<Rows...>(state)) {
			return false;
		}
		if (host_ == nullptr) {
			for (std::size_t l = 0; l < modern::state::kMaxLayers; ++l) {
				remap_slots(l, state.layers[l].slots);
			}
			state_ = state;
			publish(state_);
			return true;
		}
		reclaim();
		// A generation handed over and not yet taken is undone first: its kept pools go back to the generation it was
		// built from (the one playing), so the new one is built from that and nothing playing is ever freed.
		const int replaced = pending_.exchange(-1, std::memory_order_acq_rel);
		if (replaced >= 0) {
			Gen& r = gens_[static_cast<std::size_t>(replaced)];
			const int back = r.source;
			r.unwind(back >= 0 ? &gens_[static_cast<std::size_t>(back)] : nullptr, *host_);
			latest_ = back;
			state_ = back >= 0 ? gens_[static_cast<std::size_t>(back)].requested : state_;
		}
		const int slot = free_generation();
		if (slot < 0) {
			publish(state_); // the state kept, an undone one's no longer
			return false;
		}
		Gen& g = gens_[static_cast<std::size_t>(slot)];
		Gen* from = latest_ >= 0 ? &gens_[static_cast<std::size_t>(latest_)] : nullptr;
		if (!g.build(state, from, latest_, *host_, &slot_host_)) {
			publish(state_);
			return false;
		}
		g.phase.store(modern::audio::layers::Phase::Built, std::memory_order_relaxed);
		pending_.store(slot, std::memory_order_release);
		latest_ = slot;
		state_ = state;
		publish(state_);
		return true;
	}

	void start_processing() {}
	void stop_processing() {}

	/// @brief Frees the generations the audio tier retired (interaction tier: CLAP's on_main_thread, which the audio
	/// tier asks for when it retires one).
	void on_main_thread() {
		if (host_ != nullptr) {
			reclaim();
		}
		apply_settings();
	}

	plugin::Status process(const plugin::ProcessIn& in, plugin::ProcessOut& out) {
		if (in.frames == 0) {
			for (const plugin::Event& e : in.events) {
				if (const auto* p = std::get_if<plugin::ParamValue>(&e.body)) {
					on(*p, 0);
				}
				else if (const auto* m = std::get_if<plugin::ParamMod>(&e.body)) {
					on(*m, 0);
				}
			}
			return status();
		}
		ends_ = out.note_ends;
		transport_ = in.transport;
		swapped_ = false;
		// A new state waits while the one it replaced is still fading: one switch at a time, each fade whole.
		if (fading_ < 0) {
			take_pending();
		}
		if (current_ >= 0) {
			gens_[static_cast<std::size_t>(current_)].read_tables(*host_);
		}
		frames_ = in.frames;
		clock_ = {.tempo = in.transport.tempo,
		          .beat = in.transport.beat,
		          .playing = in.transport.playing,
		          .valid = in.transport.valid,
		          .beat_valid = in.transport.beat_valid};
		for (const plugin::Event& e : in.events) {
			std::visit([&](const auto& body) { on(body, e.offset); }, e.body);
		}
		std::ranges::fill(out.left.first(in.frames), 0.f);
		std::ranges::fill(out.right.first(in.frames), 0.f);
		if (out.engine_view != nullptr) {
			// Not sounding until the watched layer's parts say so; its values stay the last that sounded
			out.engine_view->kind = plugin::EngineKind::None;
			out.engine_view->sounding = false;
		}
		render(in.frames, out);
		if (fading_ >= 0) {
			Gen& f = gens_[static_cast<std::size_t>(fading_)];
			if (fading_live_parts(f) == 0) {
				for (std::size_t l = 0; l < modern::state::kMaxLayers; ++l) {
					if (!f.layers[l].handed_on && f.layers[l].pool_address() != nullptr) {
						notes_.drop_pool(f.layers[l].pool_address(),
						                 [&](const modern::audio::layers::Note& n) { report(n); });
					}
				}
				f.phase.store(modern::audio::layers::Phase::Retired, std::memory_order_release);
				fading_ = -1;
				host_->request_main(); // to free it
			}
		}
		ends_ = nullptr;
		return status();
	}

	/// @return Cycles per block one more note adds: one more part in each layer's pool (an upper bound: a note reaches
	/// only the layers whose ranges hold it), plus each part's per-block configure.
	[[nodiscard]] uint32_t marginal_cost() const {
		if (current_ < 0) {
			return 0;
		}
		const Gen& g = gens_[static_cast<std::size_t>(current_)];
		float cycles = 0.f;
		for (std::size_t l = 0; l < g.layer_count; ++l) {
			cycles += (g.layers[l].marginal_cost() * static_cast<float>(frames_)) + kConfigureCycles;
		}
		return static_cast<uint32_t>(cycles);
	}
	/// @return The rating of the voice cull() would take, on the legacy voice's scale; none without a voice.
	/// @param skip_leaving Pass over voices already leaving (stolen, culled or choked).
	[[nodiscard]] std::optional<uint32_t> cull_rating(bool skip_leaving) const {
		const std::optional<Victim> v = victim(skip_leaving);
		return v ? std::optional<uint32_t>{v->rating} : std::nullopt;
	}
	/// @brief Fades the voice cull_rating(true) rates. Every kind fades: a float voice's fade ends within a block, so a
	/// voice already leaving is passed over rather than culled again.
	void cull(plugin::CullKind /*kind*/) {
		const std::optional<Victim> v = victim(true);
		if (v) {
			gens_[static_cast<std::size_t>(current_)].layers[v->layer].with_pool(
			    [&](auto& pool) { pool.fade(v->voice); });
		}
	}
	/// @return Sounding voices not already leaving, across the layers.
	[[nodiscard]] uint32_t voice_count() const {
		if (current_ < 0) {
			return 0;
		}
		const Gen& g = gens_[static_cast<std::size_t>(current_)];
		uint32_t count = 0;
		for (std::size_t l = 0; l < g.layer_count; ++l) {
			g.layers[l].for_each_voice([&](const modern::audio::layers::VoiceFacts& f) { count += f.leaving ? 0 : 1; });
		}
		return count;
	}

private:
	static constexpr uint32_t kMaxBlock = 128;
	/// A part's per-block configure on the A9, in cycles: the warp voice's (docs/dev/a9_dsp_performance.md, "Float warp
	/// voice through the pool").
	static constexpr float kConfigureCycles = 3200.f;

	/// The voice a cull takes: its layer, its pool's id for it, its rating.
	struct Victim {
		std::size_t layer = 0;
		uint32_t voice = 0;
		uint32_t rating = 0;
	};
	/// The highest-rated voice, rated as the legacy voice rates itself: priority (bits 30–31), this instrument's voice
	/// count (27–29), a released voice above a held one (24–26, the envelope stage), the oldest first (0–23).
	[[nodiscard]] std::optional<Victim> victim(bool skip_leaving) const {
		if (current_ < 0) {
			return std::nullopt;
		}
		const Gen& g = gens_[static_cast<std::size_t>(current_)];
		const uint32_t count = std::min<uint32_t>(voice_count(), 7);
		const auto priority = static_cast<uint32_t>(g.state.priority);
		std::optional<Victim> best;
		for (std::size_t l = 0; l < g.layer_count; ++l) {
			g.layers[l].for_each_voice([&](const modern::audio::layers::VoiceFacts& f) {
				if (skip_leaving && f.leaving) {
					return;
				}
				constexpr uint32_t kHeldStage = 3;     // the legacy envelope's SUSTAIN
				constexpr uint32_t kReleasedStage = 4; // its RELEASE
				const uint32_t rating = ((3 - priority) << 30) + (count << 27)
				                        + ((f.released ? kReleasedStage : kHeldStage) << 24)
				                        + ((0U - f.order) & 0xFFFFFFU);
				if (!best || rating > best->rating) {
					best = Victim{.layer = l, .voice = f.voice, .rating = rating};
				}
			});
		}
		return best;
	}
	struct Published {
		std::array<plugin::FloatParam, modern::state::kMaxRowParams + modern::state::kLayerParamCount
		                                   + (modern::state::kMaxLayers * modern::audio::layers::kMaxSlotDestinations)>
		    params{};
		std::size_t count = 0;
	};
	/// The slots each layer's values follow: by position, each slot's id and kind word (the tier that owns the values).
	struct SlotTable {
		std::array<effects::SlotId, effects::kMaxSlots> ids{};
		std::array<uint32_t, effects::kMaxSlots> kinds{};
		std::array<std::span<const plugin::FloatParam>, effects::kMaxSlots> params{}; ///< Each kind's, looked up once.
		std::size_t count = 0;
	};
	/// A slot param's value that came while a new generation waited (or for a slot the playing one lacks): applied
	/// again once the new generation takes over, against its slots.
	struct HeldSlotValue {
		uint32_t id = 0; ///< The param's id, its layer's included.
		float value = 0.f;
	};

	/// Every layer's values at its row's defaults (the first row's before a state names one), level 1, pan 0.
	void reset_values() {
		using First = std::tuple_element_t<0, std::tuple<Rows...>>;
		for (std::size_t l = 0; l < modern::state::kMaxLayers; ++l) {
			reset_layer_values<First>(l);
			values_row_[l] = 0;
			for (std::size_t k = 0; k < modern::state::kLayerParamCount; ++k) {
				values_.own[l][k] = modern::audio::layers::kLayerParams[k].default_value;
				shown_own_[l][k].store(modern::audio::layers::kLayerParams[k].default_value, std::memory_order_relaxed);
			}
		}
	}
	template <class R>
	void reset_layer_values(std::size_t layer) {
		values_.row[layer].fill(0.f);
		values_.row_mod[layer].fill(0.f);
		for (const plugin::FloatParam& p : R::params()) {
			values_.row[layer][p.id.value] = p.default_value;
			shown_[layer][p.id.value].store(p.default_value, std::memory_order_relaxed);
		}
	}

	/// The audio tier takes the generation set_state handed over, if any.
	void take_pending() {
		const int p = pending_.exchange(-1, std::memory_order_acq_rel);
		if (p < 0) {
			return;
		}
		fading_ = current_;
		current_ = p;
		swapped_ = true;
		Gen& next = gens_[static_cast<std::size_t>(p)];
		next.phase.store(modern::audio::layers::Phase::Current, std::memory_order_relaxed);
		if (fading_ >= 0) {
			Gen& old = gens_[static_cast<std::size_t>(fading_)];
			old.phase.store(modern::audio::layers::Phase::Fading, std::memory_order_relaxed);
			for (std::size_t l = 0; l < modern::state::kMaxLayers; ++l) {
				if (!old.layers[l].handed_on) {
					old.layers[l].fade_all();
				}
			}
		}
		start_layers(next);
	}

	/// A generation starts playing: a layer whose values belong to another row takes its row's defaults (values set
	/// for the same row, before activation or by a load, are kept), and every pool gets its Shared and costs from the
	/// generation's sound (a kept pool's sound may have changed); each block sets its pool's settings from ENV 1.
	void start_layers(Gen& g) {
		for (std::size_t l = 0; l < g.layer_count; ++l) {
			modern::audio::layers::LayerRun<Rows...>& run = g.layers[l];
			const auto row = static_cast<int>(g.state.layers[l].engine.index());
			if (values_row_[l] != row) {
				modern::audio::layers::with_row<Rows...>(g.state.layers[l].engine.index(),
				                                         [&]<class R> { reset_layer_values<R>(l); });
				values_row_[l] = row;
			}
			run.rebuild_shared(g.state.layers[l], values_.row[l], context_);
		}
		for (std::size_t l = 0; l < modern::state::kMaxLayers; ++l) {
			remap_slots(l, g.state.layers[l].slots);
		}
		replay_held_slot_values();
	}

	/// The kind word of slot kind @p kind: equal words, the same kind.
	[[nodiscard]] static uint32_t kind_word(std::string_view kind) {
		uint32_t h = 2166136261U;
		for (const char c : kind) {
			h = (h ^ static_cast<uint8_t>(c)) * 16777619U;
		}
		return h;
	}
	/// Layer @p l's slot values follow its slots to @p chain: a slot with the same id and kind keeps its values (at its
	/// new position), a new or changed one takes its kind's defaults (the tier that owns the values).
	void remap_slots(std::size_t l, const effects::ChainState& chain) {
		modern::audio::layers::LayerValues::SlotValues next{};
		modern::audio::layers::LayerValues::SlotValues next_mod{};
		SlotTable table;
		const std::size_t count = std::min<std::size_t>(chain.count, effects::kMaxSlots);
		for (std::size_t k = 0; k < count; ++k) {
			const effects::SlotState& slot = chain.slots[k];
			const uint32_t word = kind_word(slot.kind);
			table.ids[k] = slot.id;
			table.kinds[k] = word;
			const std::span<const plugin::FloatParam> params = effects::kinds::kind_params(slot.kind);
			table.params[k] = params;
			bool kept = false;
			for (std::size_t j = 0; j < slot_table_[l].count; ++j) {
				if (slot_table_[l].ids[j] == slot.id && slot_table_[l].kinds[j] == word) {
					next[k] = values_.slot[l][j];
					next_mod[k] = values_.slot_mod[l][j]; // a host's modulation stays with its slot
					kept = true;
				}
			}
			if (!kept) {
				for (std::size_t i = 0; i < params.size(); ++i) {
					if (const std::optional<uint32_t> index = modern::audio::layers::slot_index(params[i], i)) {
						next[k][*index] = params[i].default_value;
					}
				}
			}
		}
		table.count = count;
		values_.slot[l] = next;
		values_.slot_mod[l] = next_mod;
		for (std::size_t k = 0; k < effects::kMaxSlots; ++k) {
			shown_slot_id_[l][k].store(k < count ? table.ids[k] : effects::SlotId{0}, std::memory_order_relaxed);
			for (std::size_t i = 0; i < modern::state::kSlotParamStride; ++i) {
				shown_slot_[l][k][i].store(next[k][i], std::memory_order_relaxed);
			}
		}
		slot_table_[l] = table;
	}

	/// @p next without the cables onto a slot param its own slots do not have (a slot gone, or a kind without that
	/// param), and the depth cables onto those cables' depth slots that no cable left uses.
	[[nodiscard]] static State without_unresolved_slot_cables(const State& next) {
		State out = next;
		for (std::size_t l = 0; l < modern::state::kMaxLayers; ++l) {
			auto& layer = out.layers[l];
			std::array<bool, matrix::kDepthSlots> freed{};
			std::array<matrix::Cable, matrix::kMaxCables> kept{};
			std::size_t count = 0;
			for (std::size_t c = 0; c < layer.cable_count; ++c) {
				const matrix::Cable& cable = layer.cables[c];
				if (!cable.to_depth && modern::audio::layers::slot_param(cable.target)
				    && !modern::audio::layers::find_slot_param(layer.slots, cable.target)) {
					if (cable.slot < freed.size()) {
						freed[cable.slot] = true;
					}
					continue;
				}
				kept[count++] = cable;
			}
			for (std::size_t c = 0; c < count; ++c) {
				if (!kept[c].to_depth && kept[c].slot < freed.size()) {
					freed[kept[c].slot] = false; // still used
				}
			}
			layer.cable_count = 0;
			for (std::size_t c = 0; c < count; ++c) {
				const bool orphaned_here = kept[c].to_depth && kept[c].target < freed.size() && freed[kept[c].target];
				if (!orphaned_here) {
					layer.cables[layer.cable_count++] = kept[c];
				}
			}
		}
		return out;
	}

	/// The audio tier, at the block a new generation takes over: the slot values held for it land on its slots.
	void replay_held_slot_values() {
		for (std::size_t h = 0; h < held_count_; ++h) {
			set_slot_value(held_[h].id >> modern::state::kLayerShift,
			               held_[h].id & ((1U << modern::state::kLayerShift) - 1), held_[h].value);
		}
		held_count_ = 0;
	}

	/// Slot param @p local of layer @p layer set to @p value, against the slots the values follow; false when they have
	/// no such param.
	bool set_slot_value(uint32_t layer, uint32_t local, float value) {
		const SlotTable& table = slot_table_[layer];
		const auto id =
		    static_cast<effects::SlotId>((local - modern::state::kSlotParam) / modern::state::kSlotParamStride);
		const uint32_t index = (local - modern::state::kSlotParam) % modern::state::kSlotParamStride;
		for (std::size_t k = 0; k < table.count; ++k) {
			if (table.ids[k] != id) {
				continue;
			}
			for (std::size_t i = 0; i < table.params[k].size(); ++i) {
				const plugin::FloatParam& p = table.params[k][i];
				if (modern::audio::layers::slot_index(p, i) == index) {
					const float v = std::clamp(value, p.min, p.max);
					values_.slot[layer][k][index] = v;
					shown_slot_[layer][k][index].store(v, std::memory_order_relaxed);
					return true;
				}
			}
		}
		return false;
	}

	/// The published params for @p state: layer 1's row's and the layer's own, then every layer's slot params.
	void publish(const State& state) {
		Published& p = published_; // in place: the list is kilobytes
		p.count = 0;
		// A setting's value is its layer's sound's, and its row the one a setting edit is read by
		for (std::size_t l = 0; l < modern::state::kMaxLayers; ++l) {
			settings_row_[l].store(static_cast<int>(state.layers[l].engine.index()), std::memory_order_release);
			modern::audio::layers::with_row<Rows...>(state.layers[l].engine.index(), [&]<class R> {
				if constexpr (requires(const R::Sound& s) { R::setting_value(s, plugin::ParamId{}); }) {
					const auto& sound = std::get<typename R::Sound>(state.layers[l].engine);
					for (const plugin::FloatParam& param : R::params()) {
						if (param.flags.has(plugin::ParamFlag::Setting)) {
							shown_[l][param.id.value].store(R::setting_value(sound, param.id),
							                                std::memory_order_relaxed);
						}
					}
				}
			});
		}
		// The row params a host addresses (unshifted ids) are layer 1's: its own row's, whichever engine it plays
		modern::audio::layers::with_row<Rows...>(state.layers[0].engine.index(), [&]<class R> {
			for (const plugin::FloatParam& row : R::params()) {
				p.params[p.count++] = row;
			}
		});
		for (const plugin::FloatParam& own : modern::audio::layers::kLayerParams) {
			p.params[p.count++] = own;
		}
		for (std::size_t l = 0; l < std::min<std::size_t>(state.layer_count, modern::state::kMaxLayers); ++l) {
			const modern::audio::layers::LayerSlots slots{state.layers[l].slots};
			std::size_t published = 0;
			for (std::size_t k = 0; k < slots.count; ++k) {
				const std::span<const plugin::FloatParam> params = slots.slots[k].params;
				for (std::size_t i = 0; i < params.size() && published < modern::audio::layers::kMaxSlotDestinations;
				     ++i) {
					if (const std::optional<uint32_t> index = modern::audio::layers::slot_index(params[i], i)) {
						plugin::FloatParam param = params[i];
						param.id = plugin::ParamId{modern::audio::layers::slot_param_id(slots.slots[k].slot, *index)
						                           + (static_cast<uint32_t>(l) << modern::state::kLayerShift)};
						p.params[p.count++] = param;
						++published;
					}
				}
			}
		}
	}

	/// Frees the generations the audio tier retired (interaction tier).
	void reclaim() {
		for (Gen& g : gens_) {
			if (g.phase.load(std::memory_order_acquire) == modern::audio::layers::Phase::Retired) {
				g.free(*host_);
			}
		}
	}
	[[nodiscard]] int free_generation() const {
		for (std::size_t i = 0; i < gens_.size(); ++i) {
			if (gens_[i].phase.load(std::memory_order_acquire) == modern::audio::layers::Phase::Free
			    && static_cast<int>(i) != latest_) {
				return static_cast<int>(i);
			}
		}
		return -1;
	}

	/// Each event on sample @p offset of the block: notes start, release and choke there; the rest apply to the block.
	void on(const plugin::NoteOn& e, uint32_t offset) {
		if (current_ < 0) {
			return;
		}
		Gen& g = gens_[static_cast<std::size_t>(current_)];
		std::array<bool, modern::state::kMaxLayers> plays{};
		bool any = false;
		for (std::size_t l = 0; l < g.layer_count; ++l) {
			const auto& layer = g.state.layers[l];
			plays[l] = e.key >= layer.keys.low && e.key <= layer.keys.high && e.velocity >= layer.velocities.low
			           && e.velocity <= layer.velocities.high;
			any = any || plays[l];
		}
		if (!any) {
			// No layer plays it: it ends as it starts, and books nothing.
			report(
			    modern::audio::layers::Note{.note_id = e.note_id, .port = e.port, .channel = e.channel, .key = e.key});
			return;
		}
		host_->admit(marginal_cost());
		modern::audio::layers::Note evicted;
		modern::audio::layers::Note& note = notes_.start(e, evicted);
		if (evicted.live) {
			// The note map was full: its oldest note fades and ends, so no voice is left that no note can release.
			fade_note(g, evicted);
			report(evicted);
		}
		for (std::size_t l = 0; l < g.layer_count; ++l) {
			if (!plays[l]) {
				continue;
			}
			g.layers[l].note_started = true;
			g.layers[l].with_pool([&](auto& pool) {
				const uint32_t voice = pool.note_on(
				    instruments::modern::audio::pool::NoteOn{
				        .note = static_cast<float>(e.key), .velocity = e.velocity, .offset = offset},
				    host_->clock());
				if (voice != 0) { // 0: the pool refused it
					note.voices[l] = {.pool = &pool, .voice = voice};
				}
			});
		}
		if (note.silent()) {
			// Every pool refused it: it ends as it starts
			report(note);
			note.live = false;
			return;
		}
		notes_.started(note);
	}
	void on(const plugin::NoteOff& e, uint32_t offset) {
		notes_.for_each_match(e.note_id, e.port, e.channel, e.key,
		                      [&](modern::audio::layers::Note& n) { notes_.release(n); });
		for_layer_voices(e.note_id, e.port, e.channel, e.key,
		                 [offset](auto& pool, uint32_t voice) { pool.release(voice, offset); });
	}
	void on(const plugin::NoteChoke& e, uint32_t offset) {
		notes_.for_each_match(e.note_id, e.port, e.channel, e.key,
		                      [&](modern::audio::layers::Note& n) { notes_.release(n); });
		for_layer_voices(e.note_id, e.port, e.channel, e.key,
		                 [offset](auto& pool, uint32_t voice) { pool.fade(voice, offset); });
	}
	void on(const plugin::NoteExpression& e, uint32_t /*offset*/) {
		notes_.for_each_match(e.note_id, e.port, e.channel, e.key, [&](modern::audio::layers::Note& n) {
			switch (e.dim) {
			case plugin::ExpressionDim::Tuning:
				n.tuning = e.value;
				break;
			case plugin::ExpressionDim::Brightness:
				n.brightness = e.value;
				break;
			case plugin::ExpressionDim::Pressure:
				n.pressure = e.value;
				break;
			}
		});
	}
	void on(const plugin::ParamValue& e, uint32_t /*offset*/) {
		const uint32_t layer = e.id.value >> modern::state::kLayerShift;
		const uint32_t local = e.id.value & ((1U << modern::state::kLayerShift) - 1);
		if (layer >= modern::state::kMaxLayers || std::isnan(e.value)) {
			return; // a value that is not a number changes nothing
		}
		if (modern::audio::layers::layer_param(local)) {
			const plugin::FloatParam& p = modern::audio::layers::kLayerParams[local - modern::state::kLevelParam];
			const float v = std::clamp(e.value, p.min, p.max);
			values_.own[layer][local - modern::state::kLevelParam] = v;
			shown_own_[layer][local - modern::state::kLevelParam].store(v, std::memory_order_relaxed);
			return;
		}
		if (modern::audio::layers::slot_param(local)) {
			const bool landed = set_slot_value(layer, local, e.value);
			// A value for a state handed over and not yet taken (a load's values come in a block of 0 frames before the
			// block that takes it), or for a slot the playing chain lacks, is held for the take-over
			if ((current_ >= 0 && pending_.load(std::memory_order_acquire) >= 0) || !landed) {
				if (held_count_ < held_.size()) {
					held_[held_count_++] = {.id = e.id.value, .value = e.value};
				}
			}
			return;
		}
		if (local >= modern::state::kMaxRowParams) {
			return;
		}
		if (const plugin::FloatParam* p = setting_param(layer, local); p != nullptr) {
			// A setting picks code: it rewrites the layer's sound, through set_state on the interaction tier (a kind
			// can change what the pool allocates). Shown at once; it reaches the next notes once applied, unless a
			// state the host sets first replaces it (the serial it was taken under).
			const float step = std::clamp(std::round(e.value), p->min, p->max);
			shown_[layer][local].store(step, std::memory_order_relaxed);
			const uint32_t serial = state_serial_.load(std::memory_order_acquire) & 0xFFFFU;
			pending_settings_[layer][local].store((serial << 16) | static_cast<uint16_t>(static_cast<int16_t>(step)),
			                                      std::memory_order_release);
			if (host_ != nullptr) {
				host_->request_main();
			}
			else {
				apply_settings(); // inactive: a flush on the interaction tier itself
			}
			return;
		}
		const float v = clamp_row_value(layer, local, e.value);
		values_.row[layer][local] = v;
		shown_[layer][local].store(v, std::memory_order_relaxed);
		if (current_ >= 0) {
			gens_[static_cast<std::size_t>(current_)].layers[layer].mark_param(plugin::ParamId{local});
		}
	}
	/// The host's modulation of a param: its amount, in plain units, added to the param's value as a knob moved (a
	/// note's own modulation acts on the layer).
	void on(const plugin::ParamMod& e, uint32_t /*offset*/) {
		const uint32_t layer = e.id.value >> modern::state::kLayerShift;
		const uint32_t local = e.id.value & ((1U << modern::state::kLayerShift) - 1);
		if (layer >= modern::state::kMaxLayers) {
			return;
		}
		if (modern::audio::layers::layer_param(local)) {
			values_.own_mod[layer][local - modern::state::kLevelParam] = e.amount;
		}
		else if (modern::audio::layers::slot_param(local)) {
			const SlotTable& table = slot_table_[layer];
			const auto id =
			    static_cast<effects::SlotId>((local - modern::state::kSlotParam) / modern::state::kSlotParamStride);
			for (std::size_t k = 0; k < table.count; ++k) {
				if (table.ids[k] == id) {
					values_.slot_mod[layer][k][(local - modern::state::kSlotParam) % modern::state::kSlotParamStride] =
					    e.amount;
				}
			}
		}
		else if (local < modern::state::kMaxRowParams) {
			values_.row_mod[layer][local] = e.amount;
		}
	}

	/// @return Row param @p local when it is a setting of the row layer @p layer plays in the newest state (the one
	/// the host was shown: a state set while inactive, or handed over and not yet taken, included), or null.
	[[nodiscard]] const plugin::FloatParam* setting_param(uint32_t layer, uint32_t local) const {
		const plugin::FloatParam* found = nullptr;
		modern::audio::layers::with_row<Rows...>(
		    static_cast<std::size_t>(settings_row_[layer].load(std::memory_order_acquire)), [&]<class R> {
			    for (const plugin::FloatParam& p : R::params()) {
				    found = p.id.value == local && p.flags.has(plugin::ParamFlag::Setting) ? &p : found;
			    }
		    });
		return found;
	}

	/// The setting values the audio tier took, written into the newest state (interaction tier): each layer's sound
	/// rewritten by its row, then set_state, which keeps or rebuilds the pools as the new sound needs.
	void apply_settings() {
		std::optional<State> next;
		bool changed = false;
		const uint32_t serial = state_serial_.load(std::memory_order_acquire) & 0xFFFFU;
		for (std::size_t l = 0; l < modern::state::kMaxLayers; ++l) {
			for (std::size_t local = 0; local < modern::state::kMaxRowParams; ++local) {
				const uint32_t taken = pending_settings_[l][local].exchange(kNoSetting, std::memory_order_acq_rel);
				if (taken == kNoSetting || (taken >> 16) != serial) {
					continue; // none, or taken before a state the host set since
				}
				const auto v = static_cast<int16_t>(static_cast<uint16_t>(taken & 0xFFFFU));
				if (!next) {
					next = state_; // the newest: a state handed over and not yet taken included
				}
				modern::audio::layers::with_row<Rows...>(next->layers[l].engine.index(), [&]<class R> {
					if constexpr (requires(R::Sound& s) { R::set_setting(s, plugin::ParamId{}, 0.f); }) {
						changed = R::set_setting(std::get<typename R::Sound>(next->layers[l].engine),
						                         plugin::ParamId{static_cast<uint32_t>(local)}, static_cast<float>(v))
						          || changed;
					}
				});
			}
		}
		if (changed) {
			applying_settings_ = true;
			std::ignore = set_state(*next);
			applying_settings_ = false;
		}
	}

	/// @p v held to the range of row param @p local of the row whose values layer @p layer holds.
	[[nodiscard]] float clamp_row_value(uint32_t layer, uint32_t local, float v) const {
		modern::audio::layers::with_row<Rows...>(static_cast<std::size_t>(values_row_[layer]), [&]<class R> {
			for (const plugin::FloatParam& p : R::params()) {
				if (p.id.value == local) {
					v = std::clamp(v, p.min, p.max);
				}
			}
		});
		return v;
	}

	/// Fades every voice @p note plays in @p g's pools.
	void fade_note(Gen& g, const modern::audio::layers::Note& note) {
		for (std::size_t l = 0; l < modern::state::kMaxLayers; ++l) {
			const modern::audio::layers::LayerVoice v = note.voices[l];
			if (v.pool == nullptr) {
				continue;
			}
			g.layers[l].with_pool([&](auto& pool) {
				if (&pool == v.pool) {
					pool.fade(v.voice);
				}
			});
		}
	}

	/// The live parts of @p f's pools that no newer generation plays.
	[[nodiscard]] static std::size_t fading_live_parts(const Gen& f) {
		std::size_t n = 0;
		for (std::size_t l = 0; l < f.layer_count; ++l) {
			n += f.layers[l].handed_on ? 0 : f.layers[l].live_parts();
		}
		return n;
	}

	/// Calls `f(pool, voice)` for every voice of every note the event names, in the current generation's pools.
	template <class F>
	void for_layer_voices(plugin::NoteId note_id, int16_t port, int16_t channel, int16_t key, const F& f) {
		if (current_ < 0) {
			return;
		}
		Gen& g = gens_[static_cast<std::size_t>(current_)];
		notes_.for_each_match(note_id, port, channel, key, [&](modern::audio::layers::Note& n) {
			for (std::size_t l = 0; l < modern::state::kMaxLayers; ++l) {
				const modern::audio::layers::LayerVoice v = n.voices[l];
				if (v.pool == nullptr) {
					continue;
				}
				g.layers[l].with_pool([&](auto& pool) {
					if (&pool == v.pool) {
						f(pool, v.voice);
					}
				});
			}
		});
	}

	/// Renders a block: the playing generation's layers, then the fading one's. A layer with a chain renders into the
	/// layer buffer (with its fading predecessor's voices), runs the chain over it (crossfading from the replaced chain
	/// on the block a new one takes over) and adds it to @p out; a layer without one renders straight into @p out.
	void render(uint32_t n, plugin::ProcessOut& out) {
		Gen* g = current_ >= 0 ? &gens_[static_cast<std::size_t>(current_)] : nullptr;
		Gen* f = fading_ >= 0 ? &gens_[static_cast<std::size_t>(fading_)] : nullptr;
		std::array<bool, modern::state::kMaxLayers> fading_done{};
		chain_status_.fill(plugin::Status::Sleep);
		// The watched layer of the playing generation reports into the host's record this block
		modern::audio::layers::LayerRun<Rows...>* watched =
		    g != nullptr && out.engine_view != nullptr && out.engine_view_layer < g->layer_count
		        ? &g->layers[out.engine_view_layer]
		        : nullptr;
		if (watched != nullptr) {
			watched->view = out.engine_view;
		}
		for (std::size_t l = 0; g != nullptr && l < g->layer_count; ++l) {
			modern::audio::layers::LayerRun<Rows...>& run = g->layers[l];
			run.rebuild_if_dirty(g->state.layers[l], values_.row[l], context_);
			effects::SlotChain* chain = g->chains[l] ? &*g->chains[l] : nullptr;
			// The block a generation without a chain here replaces one with: the old chain fades out over it
			const bool fading_out = chain == nullptr && swapped_ && f != nullptr && l < f->layer_count && f->chains[l];
			if (chain == nullptr && !fading_out) {
				run.render(n, values_, l, context_, notes_, clock_, out.left, out.right);
				retire_voices(run);
				continue;
			}
			fading_done[l] = render_chained(*g, f, l, chain, n, out);
		}
		for (std::size_t l = 0; f != nullptr && l < f->layer_count; ++l) {
			modern::audio::layers::LayerRun<Rows...>& run = f->layers[l];
			if (run.handed_on || fading_done[l]) {
				continue;
			}
			run.rebuild_if_dirty(f->state.layers[l], values_.row[l], context_);
			// The replaced chain plays on for its own fading voices where no new chain took its place
			const bool replaced = g != nullptr && l < g->layer_count && g->chains[l];
			effects::SlotChain* chain = f->chains[l] && !replaced ? &*f->chains[l] : nullptr;
			if (chain == nullptr) {
				run.render(n, values_, l, context_, notes_, clock_, out.left, out.right);
				continue;
			}
			const std::span<float> left{layer_left_.data(), n};
			const std::span<float> right{layer_right_.data(), n};
			std::ranges::fill(left, 0.f);
			std::ranges::fill(right, 0.f);
			run.render(n, values_, l, context_, notes_, clock_, left, right);
			std::ignore = chain->process(left, right, transport_, {});
			add_layer(out, n);
		}
		if (watched != nullptr) {
			watched->view = nullptr;
		}
	}

	/// Layer @p l of @p g through its @p chain (null: none, on the block its predecessor's fades out): its voices (and
	/// its fading predecessor's in @p f) into the layer buffer, the chain over it (on the block @p g took over,
	/// crossfading from @p f's chain, or from the dry layer, to it, or to the dry layer) and the buffer into @p out.
	/// @return Whether @p f's layer was rendered here.
	bool render_chained(Gen& g, Gen* f, std::size_t l, effects::SlotChain* chain, uint32_t n, plugin::ProcessOut& out) {
		const std::span<float> left{layer_left_.data(), n};
		const std::span<float> right{layer_right_.data(), n};
		std::ranges::fill(left, 0.f);
		std::ranges::fill(right, 0.f);
		modern::audio::layers::LayerRun<Rows...>& run = g.layers[l];
		run.render(n, values_, l, context_, notes_, clock_, left, right);
		retire_voices(run);
		const bool predecessor = f != nullptr && l < f->layer_count;
		const bool fading_here = predecessor && !f->layers[l].handed_on;
		if (fading_here) {
			f->layers[l].rebuild_if_dirty(f->state.layers[l], values_.row[l], context_);
			f->layers[l].render(n, values_, l, context_, notes_, clock_, left, right);
		}
		const std::span<const effects::SlotEvents> events =
		    chain != nullptr ? slot_events(g, l) : std::span<const effects::SlotEvents>{};
		effects::SlotChain* old = swapped_ && predecessor && f->chains[l] ? &*f->chains[l] : nullptr;
		const bool swap = swapped_ && f != nullptr && (chain == nullptr || chain->changed());
		chain_status_[l] = swap ? effects::crossfade(old, chain, left, right, transport_, events)
		                        : chain->process(left, right, transport_, events);
		add_layer(out, n);
		return fading_here;
	}

	/// The notes of @p run's retired voices end.
	void retire_voices(modern::audio::layers::LayerRun<Rows...>& run) {
		run.for_each_retired([&](const void* pool, uint32_t voice) {
			notes_.retire(pool, voice, [&](const modern::audio::layers::Note& note) { report(note); });
		});
	}

	/// Layer @p l's slots' param events for this block (audio tier): the slot program over the layer pass's sources.
	[[nodiscard]] std::span<const effects::SlotEvents> slot_events(Gen& g, std::size_t l) {
		for (auto& list : slot_lists_) {
			list.clear();
		}
		g.layers[l].slot_events(values_, l, slot_lists_);
		std::size_t count = 0;
		const effects::ChainState& chain = g.state.layers[l].slots;
		for (std::size_t k = 0; k < std::min<std::size_t>(chain.count, effects::kMaxSlots); ++k) {
			if (!slot_lists_[k].events().empty()) {
				slot_events_[count++] = {.slot = chain.slots[k].id, .events = slot_lists_[k].events()};
			}
		}
		return {slot_events_.data(), count};
	}

	/// Adds the layer buffer's first @p n samples to @p out.
	void add_layer(plugin::ProcessOut& out, uint32_t n) {
		for (uint32_t i = 0; i < n; ++i) {
			out.left[i] += layer_left_[i];
			out.right[i] += layer_right_[i];
		}
	}

	void report(const modern::audio::layers::Note& note) {
		if (ends_ != nullptr) {
			std::ignore = ends_->push(note.end());
		}
	}

	[[nodiscard]] plugin::Status status() const {
		if (fading_ >= 0) {
			return plugin::Status::Continue;
		}
		if (current_ >= 0 && gens_[static_cast<std::size_t>(current_)].live_parts() > 0) {
			return plugin::Status::Continue;
		}
		// A chain still ringing after the last voice keeps the instrument live
		const bool rings =
		    std::ranges::any_of(chain_status_, [](plugin::Status s) { return s != plugin::Status::Sleep; });
		return rings ? plugin::Status::Tail : plugin::Status::Sleep;
	}

	H* host_ = nullptr;
	modern::audio::rows::RowContext context_{};
	uint32_t frames_ = kMaxBlock; ///< The last block's length.
	matrix::Clock clock_{};       ///< This block's transport, as the matrix's LFOs read it.
	State state_{};               ///< The state last set (interaction tier).
	std::array<Gen, 4> gens_{};
	int current_ = -1;             ///< The generation playing (audio tier).
	int fading_ = -1;              ///< The generation replaced at this block's edge (audio tier).
	int latest_ = -1;              ///< The generation last handed over (interaction tier).
	std::atomic<int> pending_{-1}; ///< A generation set_state built that the audio tier has not taken.
	modern::audio::layers::NoteMap notes_;
	modern::audio::layers::LayerValues values_{};             ///< The params' values (audio tier).
	std::array<int, modern::state::kMaxLayers> values_row_{}; ///< The row whose params each layer's values hold.
	static constexpr uint32_t kNoSetting = base::numeric::kMaxOf<uint32_t>; ///< No setting value waiting.
	/// Each layer's setting values the audio tier took and the interaction tier has yet to write into the state
	/// (apply_settings), by row param id: the state serial's low 16 bits it was taken under, then the step;
	/// kNoSetting where none waits.
	std::array<std::array<std::atomic<uint32_t>, modern::state::kMaxRowParams>, modern::state::kMaxLayers>
	    pending_settings_{};
	std::array<std::atomic<int>, modern::state::kMaxLayers>
	    settings_row_{};                    ///< The row each layer plays in the newest state.
	std::atomic<uint32_t> state_serial_{0}; ///< States the host has set: an edit taken before one is dropped.
	bool applying_settings_ = false;        ///< set_state called by apply_settings, which keeps the serial.
	std::array<std::array<std::atomic<float>, modern::state::kMaxRowParams>, modern::state::kMaxLayers>
	    shown_{}; ///< The same, for value().
	std::array<std::array<std::atomic<float>, modern::state::kLayerParamCount>, modern::state::kMaxLayers>
	    shown_own_{};                      ///< For value().
	plugin::NoteEnds<64>* ends_ = nullptr; ///< This block's NoteEnds, while it renders.
	Published published_{};                ///< params(): the state last set's (interaction tier).
	std::array<std::array<std::array<std::atomic<float>, modern::state::kSlotParamStride>, effects::kMaxSlots>,
	           modern::state::kMaxLayers>
	    shown_slot_{}; ///< The slots' values, by position, for value().
	std::array<SlotTable, modern::state::kMaxLayers> slot_table_{};
	/// Each position's slot id for value() (0: none), as the values follow them.
	std::array<std::array<std::atomic<effects::SlotId>, effects::kMaxSlots>, modern::state::kMaxLayers>
	    shown_slot_id_{};
	std::array<HeldSlotValue, 256> held_{};                  ///< Slot values held for the next take-over (audio tier).
	std::size_t held_count_ = 0;                             ///< The slots the values follow.
	std::optional<plugin::clap::EffectHost<H>> effect_host_; ///< The slots' host while active.
	modern::audio::layers::SlotHost slot_host_{};            ///< What generations build chains with.
	plugin::Transport transport_{};                          ///< This block's, as the chains take it.
	bool swapped_ = false;                                   ///< This block took a new generation.
	std::array<plugin::Status, modern::state::kMaxLayers> chain_status_{plugin::Status::Sleep, plugin::Status::Sleep,
	                                                                    plugin::Status::Sleep, plugin::Status::Sleep};
	std::array<float, kMaxBlock> layer_left_{};  ///< The layer buffer a chained layer renders into.
	std::array<float, kMaxBlock> layer_right_{}; ///< Its right channel.
	std::array<plugin::EventList<32>, effects::kMaxSlots> slot_lists_{}; ///< Each slot's events this block.
	std::array<effects::SlotEvents, effects::kMaxSlots> slot_events_{};  ///< Those lists by slot id.
};

/// @brief The instrument the device and the CLAP plugin build: the warp, Wavetable FM and resonator engines.
template <class H>
using ModernInstrument = Instrument<H, audio::rows::WarpRow, audio::rows::WfmRow, audio::rows::ResonatorRow>;

} // namespace deluge::instruments::modern::instrument
