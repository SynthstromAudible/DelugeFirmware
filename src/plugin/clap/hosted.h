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

#include "plugin/clap/convert.h"
#include "plugin/clap/ext/budget.h"
#include "plugin/clap/ext/state_tree.h"
#include "plugin/events.h"
#include "plugin/plugin.h"
#include "plugin/types/param.h"
#include "serialization/value.h"

#include <algorithm>
#include <clap/audio-buffer.h>
#include <clap/events.h>
#include <clap/ext/params.h>
#include <clap/plugin.h>
#include <clap/process.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <new>
#include <optional>
#include <span>
#include <utility>

/// @file
/// @brief The host's handle on any instrument across CLAP's ABI: a clap_plugin_t with the extensions the Deluge
/// reads, driven with our events and buffers.
namespace deluge::plugin::clap {

/// @brief One instrument as the host holds it. Owns the plugin: destroy() (or the destructor) destroys it.
class Hosted {
public:
	/// @brief Inits @p plugin and reads its extensions.
	/// @return nullopt (the plugin destroyed) if its init fails.
	[[nodiscard]] static std::optional<Hosted> adopt(const clap_plugin_t* plugin) {
		if (plugin == nullptr) {
			return std::nullopt;
		}
		if (!plugin->init(plugin)) {
			plugin->destroy(plugin);
			return std::nullopt;
		}
		Hosted h;
		h.in_.reset(new (std::nothrow) std::array<ClapEvent, kEvents>{}); // NOLINT(*-owning-memory): the unique_ptr's
		if (h.in_ == nullptr) {
			plugin->destroy(plugin);
			return std::nullopt;
		}
		h.plugin_ = plugin;
		h.params_ = static_cast<const clap_plugin_params_t*>(plugin->get_extension(plugin, CLAP_EXT_PARAMS));
		h.budget_ = static_cast<const DelugeBudget*>(plugin->get_extension(plugin, kBudgetExt));
		h.state_tree_ = static_cast<const DelugeStateTree*>(plugin->get_extension(plugin, kStateTreeExt));
		h.effect_cost_ = static_cast<const DelugeEffectCost*>(plugin->get_extension(plugin, kEffectCostExt));
		return h;
	}

	Hosted(const Hosted&) = delete;
	Hosted& operator=(const Hosted&) = delete;
	Hosted(Hosted&& other) noexcept { *this = std::move(other); }
	Hosted& operator=(Hosted&& other) noexcept {
		if (this != &other) {
			destroy();
			plugin_ = std::exchange(other.plugin_, nullptr);
			in_ = std::move(other.in_);
			params_ = other.params_;
			budget_ = other.budget_;
			state_tree_ = other.state_tree_;
			effect_cost_ = other.effect_cost_;
			active_ = std::exchange(other.active_, false);
			processing_ = std::exchange(other.processing_, false);
		}
		return *this;
	}
	~Hosted() { destroy(); }

	/// @brief Main thread.
	bool activate(double sample_rate, uint32_t min_frames, uint32_t max_frames) {
		active_ = plugin_->activate(plugin_, sample_rate, min_frames, max_frames);
		return active_;
	}
	/// @brief Main thread.
	void deactivate() {
		if (processing_) {
			stop();
		}
		if (active_) {
			plugin_->deactivate(plugin_);
			active_ = false;
		}
	}
	/// @return Whether it is processing (start() succeeded and no stop() since).
	[[nodiscard]] bool processing() const { return processing_; }
	/// @brief Audio thread.
	bool start() {
		processing_ = plugin_->start_processing(plugin_);
		return processing_;
	}
	/// @brief Audio thread.
	void stop() {
		plugin_->stop_processing(plugin_);
		processing_ = false;
	}

	/// @brief One block: @p events (offset order, below @p frames) in, @p left and @p right written, the plugin's
	/// note ends into @p ends when given, the host's @p transport when valid. Audio thread.
	clap_process_status process(uint32_t frames, std::span<const Event> events, std::span<float> left,
	                            std::span<float> right, NoteEnds<64>* ends, const Transport& transport = {}) {
		const clap_event_transport_t clap_transport = to_clap(transport);
		InEvents in{.count = std::min(events.size(), kEvents)};
		for (std::size_t i = 0; i < in.count; ++i) {
			(*in_)[i] = to_clap(events[i]);
		}
		in.events = in_->data();
		clap_input_events_t in_list{.ctx = &in, .size = &InEvents::size, .get = &InEvents::get};
		OutEvents out{.ends = ends};
		clap_output_events_t out_list{.ctx = &out, .try_push = &OutEvents::try_push};
		std::array<float*, 2> channels{left.data(), right.data()};
		clap_audio_buffer_t output{
		    .data32 = channels.data(), .data64 = nullptr, .channel_count = 2, .latency = 0, .constant_mask = 0};
		const clap_process_t process{.steady_time = -1,
		                             .frames_count = frames,
		                             .transport = transport.valid ? &clap_transport : nullptr,
		                             .audio_inputs = nullptr,
		                             .audio_outputs = &output,
		                             .audio_inputs_count = 0,
		                             .audio_outputs_count = 1,
		                             .in_events = &in_list,
		                             .out_events = &out_list};
		return plugin_->process(plugin_, &process);
	}

	/// @brief One block of an effect in place: @p left and @p right are its input and its output, the same buffers;
	/// @p events (offset order, below @p frames) in, the host's @p transport when valid. Audio thread.
	clap_process_status process_in_place(uint32_t frames, std::span<const Event> events, std::span<float> left,
	                                     std::span<float> right, const Transport& transport = {}) {
		const clap_event_transport_t clap_transport = to_clap(transport);
		InEvents in{.count = std::min(events.size(), kEvents)};
		for (std::size_t i = 0; i < in.count; ++i) {
			(*in_)[i] = to_clap(events[i]);
		}
		in.events = in_->data();
		clap_input_events_t in_list{.ctx = &in, .size = &InEvents::size, .get = &InEvents::get};
		OutEvents out{};
		clap_output_events_t out_list{.ctx = &out, .try_push = &OutEvents::try_push};
		std::array<float*, 2> channels{left.data(), right.data()};
		clap_audio_buffer_t buffer{
		    .data32 = channels.data(), .data64 = nullptr, .channel_count = 2, .latency = 0, .constant_mask = 0};
		const clap_process_t process{.steady_time = -1,
		                             .frames_count = frames,
		                             .transport = transport.valid ? &clap_transport : nullptr,
		                             .audio_inputs = &buffer,
		                             .audio_outputs = &buffer,
		                             .audio_inputs_count = 1,
		                             .audio_outputs_count = 1,
		                             .in_events = &in_list,
		                             .out_events = &out_list};
		return plugin_->process(plugin_, &process);
	}

	/// @brief Sets a param outside processing (CLAP's params flush). Main thread, while not processing: a processing
	/// plugin takes param changes as events in its blocks. @return false when it cannot.
	bool set_param(ParamId id, double value) {
		if (params_ == nullptr || processing_) {
			return false;
		}
		(*in_)[0] = to_clap(Event{.offset = 0, .body = ParamValue{.id = id, .value = static_cast<float>(value)}});
		(*in_)[0].value.value = value;
		InEvents in{.events = in_->data(), .count = 1};
		clap_input_events_t in_list{.ctx = &in, .size = &InEvents::size, .get = &InEvents::get};
		OutEvents out{};
		clap_output_events_t out_list{.ctx = &out, .try_push = &OutEvents::try_push};
		params_->flush(plugin_, &in_list, &out_list);
		return true;
	}
	/// @return A param's value, or nullopt.
	[[nodiscard]] std::optional<double> param(ParamId id) const {
		double value = 0.0;
		if (params_ == nullptr || !params_->get_value(plugin_, id.value, &value)) {
			return std::nullopt;
		}
		return value;
	}

	/// @brief The plugin's state as a tree. Main thread.
	bool encode(serialization::Value& out, const CodecContext& context) const {
		return state_tree_ != nullptr && state_tree_->encode(plugin_, &out, &context);
	}
	/// @brief Sets the plugin's state from a tree. Main thread.
	bool decode(const serialization::Value& in, const CodecContext& context) {
		return state_tree_ != nullptr && state_tree_->decode(plugin_, &in, &context);
	}

	/// @return An effect's cycles a sample at its activated rate; 0 for a plugin without the effect-cost table.
	[[nodiscard]] uint32_t cost_per_sample() const {
		return effect_cost_ != nullptr ? effect_cost_->cost_per_sample(plugin_) : 0;
	}
	/// @return The plugin's budget table, or null when it has none.
	[[nodiscard]] const DelugeBudget* budget() const { return budget_; }
	/// @return The plugin.
	[[nodiscard]] const clap_plugin_t* plugin() const { return plugin_; }

	/// @brief Deactivates and destroys the plugin. Main thread.
	void destroy() {
		if (plugin_ != nullptr) {
			deactivate();
			plugin_->destroy(plugin_);
			plugin_ = nullptr;
		}
	}

private:
	static constexpr std::size_t kEvents = 256; ///< The most events one block carries in; more are dropped.
	Hosted() = default;

	/// A block's events as CLAP reads them.
	struct InEvents {
		const ClapEvent* events = nullptr;
		std::size_t count = 0;
		static uint32_t size(const clap_input_events_t* list) {
			return static_cast<uint32_t>(static_cast<const InEvents*>(list->ctx)->count);
		}
		static const clap_event_header_t* get(const clap_input_events_t* list, uint32_t index) {
			const auto* self = static_cast<const InEvents*>(list->ctx);
			return index < self->count ? &self->events[index].header : nullptr;
		}
	};
	/// What the plugin sends back: its note ends.
	struct OutEvents {
		NoteEnds<64>* ends = nullptr;
		static bool try_push(const clap_output_events_t* list, const clap_event_header_t* event) {
			const auto* self = static_cast<const OutEvents*>(list->ctx);
			if (self->ends == nullptr || event->space_id != CLAP_CORE_EVENT_SPACE_ID
			    || event->type != CLAP_EVENT_NOTE_END) {
				return true;
			}
			const auto& n = reinterpret_cast<const clap_event_note_t&>(*event);
			return self->ends->push(
			    NoteEnd{.note_id = n.note_id, .port = n.port_index, .channel = n.channel, .key = n.key});
		}
	};

	const clap_plugin_t* plugin_ = nullptr;
	const clap_plugin_params_t* params_ = nullptr;
	const DelugeBudget* budget_ = nullptr;
	const DelugeStateTree* state_tree_ = nullptr;
	const DelugeEffectCost* effect_cost_ = nullptr;
	bool active_ = false;
	bool processing_ = false;
	/// A block's events as CLAP reads them, on the heap: a Hosted is made and moved on the stack, which is small.
	std::unique_ptr<std::array<ClapEvent, kEvents>> in_;
};

} // namespace deluge::plugin::clap
