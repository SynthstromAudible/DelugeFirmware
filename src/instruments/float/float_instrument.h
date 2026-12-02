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

	/// @return Layer 0's params: its row's (the first row's), then its level and pan. Another layer's are the same ids
	/// plus `layer << kLayerShift`.
	static std::span<const plugin::FloatParam> params() {
		// Built once from the rows' tables, which are not constexpr.
		static const auto published = [] { // NOLINT(bugprone-dynamic-static-initializers)
			Published p;
			using First = std::tuple_element_t<0, std::tuple<Rows...>>;
			for (const plugin::FloatParam& row : First::params()) {
				p.params[p.count++] = row;
			}
			p.params[p.count++] = plugin::FloatParam{
			    .id = plugin::ParamId{kLevelParam}, .name = "level", .min = 0.f, .max = 1.f, .default_value = 1.f};
			p.params[p.count++] = plugin::FloatParam{.id = plugin::ParamId{kPanParam},
			                                         .name = "pan",
			                                         .min = -1.f,
			                                         .max = 1.f,
			                                         .default_value = 0.f,
			                                         .flags = plugin::ParamFlag::CENTRED};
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
		if (local == kLevelParam) {
			return shown_level_[layer].load(std::memory_order_relaxed);
		}
		if (local == kPanParam) {
			return shown_pan_[layer].load(std::memory_order_relaxed);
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
		if (!g.build(state_, nullptr, host, context_)) {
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
		if (host_ == nullptr) {
			state_ = state;
			return true;
		}
		reclaim();
		const int slot = free_generation();
		if (slot < 0) {
			return false;
		}
		Gen& g = gens_[static_cast<std::size_t>(slot)];
		Gen* from = latest_ >= 0 ? &gens_[static_cast<std::size_t>(latest_)] : nullptr;
		if (!g.build(state, from, *host_, context_)) {
			return false;
		}
		g.phase.store(Phase::BUILT, std::memory_order_relaxed);
		const int replaced = pending_.exchange(slot, std::memory_order_acq_rel);
		if (replaced >= 0) {
			// Never taken by the audio tier: its own pools are not playing.
			gens_[static_cast<std::size_t>(replaced)].free(*host_);
		}
		latest_ = slot;
		state_ = state;
		return true;
	}

	void start_processing() {}
	void stop_processing() {}

	plugin::Status process(const plugin::ProcessIn& in, plugin::ProcessOut& out) {
		if (in.frames == 0) {
			for (const plugin::Event& e : in.events) {
				if (const auto* p = std::get_if<plugin::ParamValue>(&e.body)) {
					on(*p);
				}
			}
			return status();
		}
		take_pending();
		if (current_ >= 0) {
			gens_[static_cast<std::size_t>(current_)].read_tables(*host_);
		}
		frames_ = in.frames;
		for (const plugin::Event& e : in.events) {
			std::visit([&](const auto& body) { on(body); }, e.body);
		}
		std::ranges::fill(out.left.first(in.frames), 0.f);
		std::ranges::fill(out.right.first(in.frames), 0.f);
		ends_ = out.note_ends;
		if (current_ >= 0) {
			render(gens_[static_cast<std::size_t>(current_)], in.frames, out, false);
		}
		if (fading_ >= 0) {
			Gen& f = gens_[static_cast<std::size_t>(fading_)];
			render(f, in.frames, out, true);
			for (std::size_t l = 0; l < kMaxLayers; ++l) {
				if (!f.layers[l].handed_on && f.layers[l].pool_address() != nullptr) {
					notes_.drop_pool(f.layers[l].pool_address(), [&](const Note& n) { report(n); });
				}
			}
			f.phase.store(Phase::RETIRED, std::memory_order_release);
			fading_ = -1;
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
	/// @brief Fades the voice cull_rating() rates over one block.
	void cull(plugin::CullKind kind) {
		const std::optional<Victim> v = victim(kind != plugin::CullKind::IMMEDIATE);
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
		std::array<plugin::FloatParam, kMaxRowParams + 2> params{};
		std::size_t count = 0;
	};

	/// Every layer's values at its row's defaults (the first row's before a state names one), level 1, pan 0.
	void reset_values() {
		using First = std::tuple_element_t<0, std::tuple<Rows...>>;
		for (std::size_t l = 0; l < kMaxLayers; ++l) {
			reset_layer_values<First>(l);
			values_.level[l] = 1.f;
			values_.pan[l] = 0.f;
			shown_level_[l].store(1.f, std::memory_order_relaxed);
			shown_pan_[l].store(0.f, std::memory_order_relaxed);
		}
	}
	template <class R>
	void reset_layer_values(std::size_t layer) {
		values_.row[layer].fill(0.f);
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
		if (fading_ >= 0) {
			gens_[static_cast<std::size_t>(fading_)].phase.store(Phase::RETIRED, std::memory_order_release);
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

	/// A generation starts playing: a layer whose row changed takes its row's default values, and every pool gets
	/// its Shared from the generation's sound (a kept pool's sound may have changed).
	void start_layers(Gen& g) {
		for (std::size_t l = 0; l < g.layer_count; ++l) {
			LayerRun<Rows...>& run = g.layers[l];
			if (run.row_changed) {
				with_row<Rows...>(g.state.layers[l].engine.index(), [&]<class R> { reset_layer_values<R>(l); });
			}
			run.rebuild_shared(g.state.layers[l], values_.row[l], context_);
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

	void on(const plugin::NoteOn& e) {
		if (current_ < 0) {
			return;
		}
		Gen& g = gens_[static_cast<std::size_t>(current_)];
		host_->admit(marginal_cost());
		Note& note = notes_.start(e);
		for (std::size_t l = 0; l < g.layer_count; ++l) {
			const auto& layer = g.state.layers[l];
			if (e.key < layer.keys.low || e.key > layer.keys.high || e.velocity < layer.velocities.low
			    || e.velocity > layer.velocities.high) {
				continue;
			}
			g.layers[l].with_pool([&](auto& pool) {
				const uint32_t voice = pool.note_on(
				    synth::fp::NoteOn{.note = static_cast<float>(e.key), .velocity = e.velocity}, host_->clock());
				note.voices[l] = {.pool = &pool, .voice = voice};
			});
		}
		if (note.silent()) {
			note.live = false;
			report(note);
		}
	}
	void on(const plugin::NoteOff& e) {
		for_layer_voices(e.note_id, e.port, e.channel, e.key, [](auto& pool, uint32_t voice) { pool.release(voice); });
	}
	void on(const plugin::NoteChoke& e) {
		for_layer_voices(e.note_id, e.port, e.channel, e.key, [](auto& pool, uint32_t voice) { pool.fade(voice); });
	}
	void on(const plugin::NoteExpression& e) {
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
	void on(const plugin::ParamValue& e) {
		const uint32_t layer = e.id.value >> kLayerShift;
		const uint32_t local = e.id.value & ((1U << kLayerShift) - 1);
		if (layer >= kMaxLayers) {
			return;
		}
		if (local == kLevelParam) {
			values_.level[layer] = e.value;
			shown_level_[layer].store(e.value, std::memory_order_relaxed);
			return;
		}
		if (local == kPanParam) {
			values_.pan[layer] = std::clamp(e.value, -1.f, 1.f);
			shown_pan_[layer].store(values_.pan[layer], std::memory_order_relaxed);
			return;
		}
		if (local >= kMaxRowParams) {
			return;
		}
		values_.row[layer][local] = e.value;
		shown_[layer][local].store(e.value, std::memory_order_relaxed);
		if (current_ >= 0) {
			gens_[static_cast<std::size_t>(current_)].layers[layer].mark_param(plugin::ParamId{local});
		}
	}
	void on(const plugin::ParamMod& /*e*/) {}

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
			const std::span<const float> values{values_.row[l]};
			const float level = values_.level[l];
			const float pan = values_.pan[l];
			const synth::fp::StereoGain gain{.left = level * std::min(1.f, 1.f - pan),
			                                 .right = level * std::min(1.f, 1.f + pan)};
			std::array<synth::fp::StereoGain, kMaxPolyphony> gains{};
			gains.fill(gain);
			run.render(n, values, context_, notes_, std::span{gains}, out.left, out.right);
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
	State state_{};               ///< The state last set (interaction tier).
	std::array<Gen, 4> gens_{};
	int current_ = -1;             ///< The generation playing (audio tier).
	int fading_ = -1;              ///< The generation replaced at this block's edge (audio tier).
	int latest_ = -1;              ///< The generation last handed over (interaction tier).
	std::atomic<int> pending_{-1}; ///< A generation set_state built that the audio tier has not taken.
	NoteMap notes_;
	LayerValues values_{}; ///< The params' values (audio tier).
	std::array<std::array<std::atomic<float>, kMaxRowParams>, kMaxLayers> shown_{}; ///< The same, for value().
	std::array<std::atomic<float>, kMaxLayers> shown_level_{};
	std::array<std::atomic<float>, kMaxLayers> shown_pan_{};
	plugin::NoteEnds<64>* ends_ = nullptr; ///< This block's NoteEnds, while it renders.
};

} // namespace deluge::instruments::fp
