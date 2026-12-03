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

#include "instruments/float/codec.h"
#include "instruments/float/engine_row.h"
#include "instruments/float/generation.h"
#include "instruments/float/matrix.h"
#include "instruments/float/notes.h"
#include "instruments/float/state.h"
#include "plugin/instrument.h"
#include "plugin/types/plugin_id.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <variant>

/// @file
/// @brief The float instrument: layers of float engine rows, each playing its voices in a pool the instrument
/// allocates by the layer's polyphony, behind the instrument interface.
namespace deluge::instruments::fp {

/// @brief The float instrument's plugin id.
inline constexpr plugin::PluginId kFloatInstrument{"deluge.float-instrument"};

/// @brief The float instrument over host H and engine rows Rows.
/// @details **Tiers.** activate, deactivate and set_state run on the interaction tier and allocate through the host;
/// set_state builds the next generation (its pools and leases, spec §3.5) and hands it to the audio tier, which takes
/// it at its next block edge. process runs on the audio tier: the generation it replaced renders that block with its
/// voices faded and is then retired, and the interaction tier frees it at its next call. **Params** are values by
/// id: a layer's row params are the row's ids plus `layer << kLayerShift`; its level and pan are kLevelParam and
/// kPanParam plus the same. **Events** inside a block act at its edge.
template <plugin::instrument_host H, class... Rows>
class FloatInstrument {
	static_assert((float_engine_row<Rows> && ...));
	using Gen = Generation<Rows...>;

public:
	using State = fp::State<Rows...>;

	static constexpr plugin::PluginDescriptor descriptor() {
		return {.id = kFloatInstrument, .version = 1, .kind = plugin::PluginKind::INSTRUMENT};
	}
	static serialization::Value encode(const State& state, const plugin::CodecContext& /*context*/) {
		return encode_state<Rows...>(state);
	}
	static std::expected<void, plugin::StateError> decode(const serialization::Value& value, State& out,
	                                                      const plugin::CodecContext& /*context*/) {
		return decode_state<Rows...>(value, out);
	}

	/// @return Layer 0's params: its row's (the first row's), then its own (kLayerParams: level, pan, depth slots,
	/// macros, LFO rates). Another layer's are the same ids plus `layer << kLayerShift`.
	static std::span<const plugin::FloatParam> params() {
		// Built once from the rows' tables, which are not constexpr.
		static const auto published = [] { // NOLINT(bugprone-dynamic-static-initializers)
			Published p;
			using First = std::tuple_element_t<0, std::tuple<Rows...>>;
			for (const plugin::FloatParam& row : First::params()) {
				p.params[p.count++] = row;
			}
			for (const plugin::FloatParam& own : kLayerParams) {
				p.params[p.count++] = own;
			}
			return p;
		}();
		return {published.params.data(), published.count};
	}

	FloatInstrument() { reset_values(); }
	FloatInstrument(const FloatInstrument&) = delete;
	FloatInstrument& operator=(const FloatInstrument&) = delete;
	FloatInstrument(FloatInstrument&&) = delete;
	FloatInstrument& operator=(FloatInstrument&&) = delete;
	~FloatInstrument() = default;

	/// @return A param's value as last set (interaction tier).
	[[nodiscard]] float value(plugin::ParamId id) const {
		const uint32_t layer = id.value >> kLayerShift;
		const uint32_t local = id.value & ((1U << kLayerShift) - 1);
		if (layer >= kMaxLayers) {
			return 0.f;
		}
		if (layer_param(local)) {
			return shown_own_[layer][local - kLevelParam].load(std::memory_order_relaxed);
		}
		return local < kMaxRowParams ? shown_[layer][local].load(std::memory_order_relaxed) : 0.f;
	}
	/// @return The state last set.
	[[nodiscard]] const State& state() const { return state_; }

	bool activate(const plugin::Activate& activate, H& host) {
		if (activate.max_block > kMaxBlock) {
			return false;
		}
		(Rows::prepare(), ...);
		host_ = &host;
		context_ = RowContext{.sample_rate = activate.sample_rate, .max_block = activate.max_block};
		frames_ = activate.max_block;
		Gen& g = gens_[0];
		if (!g.build(state_, nullptr, -1, host)) {
			return false;
		}
		g.phase.store(Phase::CURRENT, std::memory_order_relaxed);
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
			if (g.phase.load(std::memory_order_relaxed) != Phase::FREE) {
				g.free(*host_);
			}
		}
		current_ = -1;
		fading_ = -1;
		latest_ = -1;
		notes_ = NoteMap{};
		host_ = nullptr;
	}

	/// @return false (the state unchanged) when the memory the state needs is not there.
	bool set_state(const State& state) {
		// Cables the matrix refuses are refused before anything changes: the state, a pending generation, memory
		if (!matrix_takes<Rows...>(state)) {
			return false;
		}
		if (host_ == nullptr) {
			state_ = state;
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
			return false;
		}
		Gen& g = gens_[static_cast<std::size_t>(slot)];
		Gen* from = latest_ >= 0 ? &gens_[static_cast<std::size_t>(latest_)] : nullptr;
		if (!g.build(state, from, latest_, *host_)) {
			return false;
		}
		g.phase.store(Phase::BUILT, std::memory_order_relaxed);
		pending_.store(slot, std::memory_order_release);
		latest_ = slot;
		state_ = state;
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
		if (current_ >= 0) {
			render(gens_[static_cast<std::size_t>(current_)], in.frames, out, false);
		}
		if (fading_ >= 0) {
			Gen& f = gens_[static_cast<std::size_t>(fading_)];
			render(f, in.frames, out, true);
			if (fading_live_parts(f) == 0) {
				for (std::size_t l = 0; l < kMaxLayers; ++l) {
					if (!f.layers[l].handed_on && f.layers[l].pool_address() != nullptr) {
						notes_.drop_pool(f.layers[l].pool_address(), [&](const Note& n) { report(n); });
					}
				}
				f.phase.store(Phase::RETIRED, std::memory_order_release);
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
			g.layers[l].for_each_voice([&](const VoiceFacts& f) { count += f.leaving ? 0 : 1; });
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
			g.layers[l].for_each_voice([&](const VoiceFacts& f) {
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
		std::array<plugin::FloatParam, kMaxRowParams + kLayerParamCount> params{};
		std::size_t count = 0;
	};

	/// Every layer's values at its row's defaults (the first row's before a state names one), level 1, pan 0.
	void reset_values() {
		using First = std::tuple_element_t<0, std::tuple<Rows...>>;
		for (std::size_t l = 0; l < kMaxLayers; ++l) {
			reset_layer_values<First>(l);
			values_row_[l] = 0;
			for (std::size_t k = 0; k < kLayerParamCount; ++k) {
				values_.own[l][k] = kLayerParams[k].default_value;
				shown_own_[l][k].store(kLayerParams[k].default_value, std::memory_order_relaxed);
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
		Gen& next = gens_[static_cast<std::size_t>(p)];
		next.phase.store(Phase::CURRENT, std::memory_order_relaxed);
		if (fading_ >= 0) {
			Gen& old = gens_[static_cast<std::size_t>(fading_)];
			old.phase.store(Phase::FADING, std::memory_order_relaxed);
			for (std::size_t l = 0; l < kMaxLayers; ++l) {
				if (!old.layers[l].handed_on) {
					old.layers[l].fade_all();
				}
			}
		}
		start_layers(next);
	}

	/// A generation starts playing: a layer whose values belong to another row takes its row's defaults (values set
	/// for the same row, before activation or by a load, are kept), and every pool gets its Shared and costs from the
	/// generation's sound (a kept pool's sound may have changed) and its settings from the values.
	void start_layers(Gen& g) {
		for (std::size_t l = 0; l < g.layer_count; ++l) {
			LayerRun<Rows...>& run = g.layers[l];
			const auto row = static_cast<int>(g.state.layers[l].engine.index());
			if (values_row_[l] != row) {
				with_row<Rows...>(g.state.layers[l].engine.index(), [&]<class R> { reset_layer_values<R>(l); });
				values_row_[l] = row;
			}
			run.rebuild_shared(g.state.layers[l], values_.row[l], context_);
			run.rebuild_settings(values_.row[l], context_);
		}
	}

	/// Frees the generations the audio tier retired (interaction tier).
	void reclaim() {
		for (Gen& g : gens_) {
			if (g.phase.load(std::memory_order_acquire) == Phase::RETIRED) {
				g.free(*host_);
			}
		}
	}
	[[nodiscard]] int free_generation() const {
		for (std::size_t i = 0; i < gens_.size(); ++i) {
			if (gens_[i].phase.load(std::memory_order_acquire) == Phase::FREE && static_cast<int>(i) != latest_) {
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
		std::array<bool, kMaxLayers> plays{};
		bool any = false;
		for (std::size_t l = 0; l < g.layer_count; ++l) {
			const auto& layer = g.state.layers[l];
			plays[l] = e.key >= layer.keys.low && e.key <= layer.keys.high && e.velocity >= layer.velocities.low
			           && e.velocity <= layer.velocities.high;
			any = any || plays[l];
		}
		if (!any) {
			// No layer plays it: it ends as it starts, and books nothing.
			report(Note{.note_id = e.note_id, .port = e.port, .channel = e.channel, .key = e.key});
			return;
		}
		host_->admit(marginal_cost());
		Note evicted;
		Note& note = notes_.start(e, evicted);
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
				    synth::fp::NoteOn{.note = static_cast<float>(e.key), .velocity = e.velocity, .offset = offset},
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
		}
	}
	void on(const plugin::NoteOff& e, uint32_t offset) {
		for_layer_voices(e.note_id, e.port, e.channel, e.key,
		                 [offset](auto& pool, uint32_t voice) { pool.release(voice, offset); });
	}
	void on(const plugin::NoteChoke& e, uint32_t offset) {
		for_layer_voices(e.note_id, e.port, e.channel, e.key,
		                 [offset](auto& pool, uint32_t voice) { pool.fade(voice, offset); });
	}
	void on(const plugin::NoteExpression& e, uint32_t /*offset*/) {
		notes_.for_each_match(e.note_id, e.port, e.channel, e.key, [&](Note& n) {
			switch (e.dim) {
			case plugin::ExpressionDim::TUNING:
				n.tuning = e.value;
				break;
			case plugin::ExpressionDim::BRIGHTNESS:
				n.brightness = e.value;
				break;
			case plugin::ExpressionDim::PRESSURE:
				n.pressure = e.value;
				break;
			}
		});
	}
	void on(const plugin::ParamValue& e, uint32_t /*offset*/) {
		const uint32_t layer = e.id.value >> kLayerShift;
		const uint32_t local = e.id.value & ((1U << kLayerShift) - 1);
		if (layer >= kMaxLayers) {
			return;
		}
		if (layer_param(local)) {
			const plugin::FloatParam& p = kLayerParams[local - kLevelParam];
			const float v = std::clamp(e.value, p.min, p.max);
			values_.own[layer][local - kLevelParam] = v;
			shown_own_[layer][local - kLevelParam].store(v, std::memory_order_relaxed);
			return;
		}
		if (local >= kMaxRowParams) {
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
		const uint32_t layer = e.id.value >> kLayerShift;
		const uint32_t local = e.id.value & ((1U << kLayerShift) - 1);
		if (layer >= kMaxLayers) {
			return;
		}
		if (layer_param(local)) {
			values_.own_mod[layer][local - kLevelParam] = e.amount;
		}
		else if (local < kMaxRowParams) {
			values_.row_mod[layer][local] = e.amount;
		}
	}

	/// @p v held to the range of row param @p local of the row whose values layer @p layer holds.
	[[nodiscard]] float clamp_row_value(uint32_t layer, uint32_t local, float v) const {
		with_row<Rows...>(static_cast<std::size_t>(values_row_[layer]), [&]<class R> {
			for (const plugin::FloatParam& p : R::params()) {
				if (p.id.value == local) {
					v = std::clamp(v, p.min, p.max);
				}
			}
		});
		return v;
	}

	/// Fades every voice @p note plays in @p g's pools.
	void fade_note(Gen& g, const Note& note) {
		for (std::size_t l = 0; l < kMaxLayers; ++l) {
			const LayerVoice v = note.voices[l];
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
		notes_.for_each_match(note_id, port, channel, key, [&](Note& n) {
			for (std::size_t l = 0; l < kMaxLayers; ++l) {
				const LayerVoice v = n.voices[l];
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

	void render(Gen& g, uint32_t n, plugin::ProcessOut& out, bool fading) {
		for (std::size_t l = 0; l < g.layer_count; ++l) {
			LayerRun<Rows...>& run = g.layers[l];
			if (fading && run.handed_on) {
				continue;
			}
			run.rebuild_if_dirty(g.state.layers[l], values_.row[l], context_);
			run.render(n, values_, l, context_, notes_, clock_, out.left, out.right);
			if (!fading) {
				run.for_each_retired([&](const void* pool, uint32_t voice) {
					notes_.retire(pool, voice, [&](const Note& note) { report(note); });
				});
			}
		}
	}

	void report(const Note& note) {
		if (ends_ != nullptr) {
			std::ignore = ends_->push(note.end());
		}
	}

	[[nodiscard]] plugin::Status status() const {
		if (fading_ >= 0) {
			return plugin::Status::CONTINUE;
		}
		if (current_ >= 0 && gens_[static_cast<std::size_t>(current_)].live_parts() > 0) {
			return plugin::Status::CONTINUE;
		}
		return plugin::Status::SLEEP;
	}

	H* host_ = nullptr;
	RowContext context_{};
	uint32_t frames_ = kMaxBlock; ///< The last block's length.
	mf::Clock clock_{};           ///< This block's transport, as the matrix's LFOs read it.
	State state_{};               ///< The state last set (interaction tier).
	std::array<Gen, 4> gens_{};
	int current_ = -1;             ///< The generation playing (audio tier).
	int fading_ = -1;              ///< The generation replaced at this block's edge (audio tier).
	int latest_ = -1;              ///< The generation last handed over (interaction tier).
	std::atomic<int> pending_{-1}; ///< A generation set_state built that the audio tier has not taken.
	NoteMap notes_;
	LayerValues values_{};                     ///< The params' values (audio tier).
	std::array<int, kMaxLayers> values_row_{}; ///< The row whose params each layer's values hold.
	std::array<std::array<std::atomic<float>, kMaxRowParams>, kMaxLayers> shown_{};        ///< The same, for value().
	std::array<std::array<std::atomic<float>, kLayerParamCount>, kMaxLayers> shown_own_{}; ///< For value().
	plugin::NoteEnds<64>* ends_ = nullptr; ///< This block's NoteEnds, while it renders.
};

} // namespace deluge::instruments::fp
