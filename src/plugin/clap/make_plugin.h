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

#include "plugin/clap/clap_host.h"
#include "plugin/clap/convert.h"
#include "plugin/clap/ext/budget.h"
#include "plugin/clap/ext/state_tree.h"
#include "plugin/effect.h"
#include "plugin/events.h"
#include "plugin/instrument.h"
#include "plugin/plugin.h"
#include "plugin/types/cull_kind.h"
#include "plugin/types/param_mapping.h"
#include "serialization/parse_json.h"
#include "serialization/tree.h"
#include "serialization/value.h"
#include "serialization/write_json.h"

#include <array>
#include <clap/events.h>
#include <clap/ext/audio-ports.h>
#include <clap/ext/note-ports.h>
#include <clap/ext/params.h>
#include <clap/ext/state.h>
#include <clap/ext/tail.h>
#include <clap/host.h>
#include <clap/id.h>
#include <clap/plugin.h>
#include <clap/process.h>

#include <algorithm>
#include <atomic>
#include <bit>
#include <cctype>
#include <charconv>
#include <clap/stream.h>
#include <climits>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <tuple>
#include <utility>
#include <vector>

/// @file
/// @brief The one adapter between a plugin and CLAP's ABI: any instrument (plugin/instrument.h) or effect
/// (plugin/effect.h) template, given the host it is instantiated over, becomes a clap_plugin_t serving params, state
/// and the Deluge's state-tree extension; an instrument's audio output, note input and budget extension, or an
/// effect's in-place audio port pair and tail extension.
namespace deluge::plugin::clap {

/// @brief The longest piece the adapter hands its instrument; longer CLAP blocks are split.
inline constexpr uint32_t kMaxPiece = 128;
/// @brief The most events one CLAP block carries in; more are dropped.
inline constexpr std::size_t kMaxBlockEvents = 256;

/// @brief A clap_plugin_t over the instrument or effect I<ClapHost>.
/// @details Main-thread calls (init, activate, deactivate, the params, state and state-tree extensions) and
/// audio-thread calls (start/stop_processing, process, the budget extension) reach the instrument as its own calls
/// on the interaction and audio tiers. A CLAP block longer than kMaxPiece is split, events by offset. Param events
/// a host flushes outside processing are applied at once by a process of 0 frames, active or not. An effect's block
/// is processed in place: the input is copied into the output first when the host gives two buffers.
template <template <class> class I>
class ClapPlugin {
	using Inst = I<ClapHost>;
	static constexpr bool kIsEffect = effect<Inst, ClapHost>;
	static_assert(kIsEffect || instrument<Inst, ClapHost>);

public:
	ClapPlugin(const clap_host_t* host, const clap_plugin_descriptor_t* descriptor) : clap_host_{host} {
		plugin_.desc = descriptor;
		plugin_.plugin_data = this;
		plugin_.init = [](const clap_plugin_t* p) { return self(p).init(); };
		// CLAP's destroy is the plugin's owner: make_plugin's new is undone here.
		plugin_.destroy = [](const clap_plugin_t* p) { delete &self(p); }; // NOLINT(cppcoreguidelines-owning-memory)
		plugin_.activate = [](const clap_plugin_t* p, double rate, uint32_t /*min_frames*/, uint32_t max_frames) {
			return self(p).activate(rate, max_frames);
		};
		plugin_.deactivate = [](const clap_plugin_t* p) { self(p).deactivate(); };
		plugin_.start_processing = [](const clap_plugin_t* p) { return self(p).start(); };
		plugin_.stop_processing = [](const clap_plugin_t* p) { self(p).stop(); };
		plugin_.reset = [](const clap_plugin_t* /*p*/) {};
		plugin_.process = [](const clap_plugin_t* p, const clap_process_t* process) {
			return self(p).process(*process);
		};
		plugin_.get_extension = [](const clap_plugin_t* p, const char* id) { return self(p).extension(id); };
		plugin_.on_main_thread = [](const clap_plugin_t* p) { self(p).main_thread(); };
	}
	ClapPlugin(const ClapPlugin&) = delete;
	ClapPlugin& operator=(const ClapPlugin&) = delete;
	ClapPlugin(ClapPlugin&&) = delete;
	ClapPlugin& operator=(ClapPlugin&&) = delete;
	~ClapPlugin() {
		if (active_) {
			deactivate();
		}
		delete mailbox_.exchange(nullptr);  // NOLINT(cppcoreguidelines-owning-memory)
		delete returned_.exchange(nullptr); // NOLINT(cppcoreguidelines-owning-memory)
	}

	/// @return The plugin CLAP calls.
	[[nodiscard]] const clap_plugin_t* plugin() const { return &plugin_; }
	/// @return The adapter behind @p p, which make_plugin<I> made.
	[[nodiscard]] static ClapPlugin& of(const clap_plugin_t* p) { return self(p); }
	/// @return The instrument, for specs and benches that look inside.
	[[nodiscard]] Inst& instrument() { return inst_; }

private:
	static ClapPlugin& self(const clap_plugin_t* p) { return *static_cast<ClapPlugin*>(p->plugin_data); }

	bool init() {
		host_ = ClapHost{clap_host_};
		return true;
	}
	bool activate(double rate, uint32_t max_frames) {
		piece_ = std::clamp<uint32_t>(max_frames, 1, kMaxPiece);
		sample_rate_ = rate;
		active_ = inst_.activate({.sample_rate = static_cast<float>(rate), .max_block = piece_}, host_);
		return active_;
	}
	void deactivate() {
		if (processing_) {
			stop();
		}
		inst_.deactivate();
		active_ = false;
		if (rescan_all_due_) {
			rescan_all();
		}
	}
	bool start() {
		if (!active_) {
			return false;
		}
		inst_.start_processing();
		processing_ = true;
		return true;
	}
	void stop() {
		inst_.stop_processing();
		processing_ = false;
	}

	/// The block's CLAP events as ours, after any flushed params kept from before activation.
	void gather(const clap_input_events_t* in) {
		events_.clear();
		const uint32_t n = in != nullptr ? in->size(in) : 0;
		for (uint32_t i = 0; i < n; ++i) {
			const clap_event_header_t* header = in->get(in, i);
			if (header == nullptr) {
				continue;
			}
			if (const std::optional<Event> e = to_ours(*header)) {
				if (!events_.push(*e)) {
					++dropped_;
				}
			}
		}
	}

	clap_process_status process(const clap_process_t& process) {
		if (!processing_ || process.audio_outputs_count < 1 || process.audio_outputs[0].channel_count < 2
		    || process.audio_outputs[0].data32 == nullptr) {
			return CLAP_PROCESS_ERROR;
		}
		gather(process.in_events);
		take_loaded();
		const Transport transport = to_ours(process.transport);
		if constexpr (kIsEffect) {
			return process_effect(process, transport);
		}
		else {
			return process_instrument(process, transport);
		}
	}

	/// An instrument's block, split into pieces, its note ends reported.
	clap_process_status process_instrument(const clap_process_t& process, const Transport& transport) {
		if (process.frames_count == 0) {
			// No audio, only events: the params are applied, as a flush would.
			ProcessOut out{};
			std::ignore = inst_.process({.frames = 0, .events = events_.events(), .transport = transport}, out);
			return CLAP_PROCESS_CONTINUE;
		}
		float* left = process.audio_outputs[0].data32[0];
		float* right = process.audio_outputs[0].data32[1];
		const std::span<const Event> all = events_.events();
		std::size_t next = 0;
		Status status = Status::Sleep;
		for (uint32_t start = 0; start < process.frames_count; start += piece_) {
			const uint32_t n = std::min(piece_, process.frames_count - start);
			piece_events_.clear();
			while (next < all.size() && all[next].offset < start + n) {
				Event e = all[next++];
				e.offset = e.offset > start ? e.offset - start : 0;
				std::ignore = piece_events_.push(e);
			}
			ends_.clear();
			ProcessOut out{.left = {left + start, n},
			               .right = {right + start, n},
			               .aux_left = {},
			               .aux_right = {},
			               .note_ends = &ends_};
			// Each piece's transport is the block's, moved on to the piece's first sample
			Transport piece_transport = transport;
			if (transport.beat_valid && transport.playing) {
				piece_transport.beat +=
				    static_cast<double>(start) * static_cast<double>(transport.tempo) / (60.0 * sample_rate_);
			}
			status = inst_.process({.frames = n, .events = piece_events_.events(), .transport = piece_transport}, out);
			report(process.out_events, start);
		}
		return to_clap_status(status);
	}

	static clap_process_status to_clap_status(Status status) {
		switch (status) {
		case Status::Continue:
			return CLAP_PROCESS_CONTINUE;
		case Status::Tail:
			return CLAP_PROCESS_TAIL;
		case Status::Sleep:
			return CLAP_PROCESS_SLEEP;
		}
		return CLAP_PROCESS_CONTINUE;
	}

	/// An effect's block: the input copied into the output when they are not the same buffers, then processed in
	/// place piece by piece.
	clap_process_status process_effect(const clap_process_t& process, const Transport& transport) {
		if (process.frames_count == 0) {
			apply(events_.events());
			return CLAP_PROCESS_CONTINUE;
		}
		float* left = process.audio_outputs[0].data32[0];
		float* right = process.audio_outputs[0].data32[1];
		const bool has_input = process.audio_inputs_count >= 1 && process.audio_inputs[0].channel_count >= 2
		                       && process.audio_inputs[0].data32 != nullptr;
		if (!has_input) {
			// No input: the effect processes silence, not what the output buffer last held
			std::fill_n(left, process.frames_count, 0.f);
			std::fill_n(right, process.frames_count, 0.f);
		}
		else {
			const float* in_left = process.audio_inputs[0].data32[0];
			const float* in_right = process.audio_inputs[0].data32[1];
			if (in_left != left) {
				std::copy_n(in_left, process.frames_count, left);
			}
			if (in_right != right) {
				std::copy_n(in_right, process.frames_count, right);
			}
		}
		const std::span<const Event> all = events_.events();
		std::size_t next = 0;
		Status status = Status::Sleep;
		for (uint32_t start = 0; start < process.frames_count; start += piece_) {
			const uint32_t n = std::min(piece_, process.frames_count - start);
			piece_events_.clear();
			while (next < all.size() && all[next].offset < start + n) {
				Event e = all[next++];
				e.offset = e.offset > start ? e.offset - start : 0;
				std::ignore = piece_events_.push(e);
			}
			Transport piece_transport = transport;
			if (transport.beat_valid && transport.playing) {
				piece_transport.beat +=
				    static_cast<double>(start) * static_cast<double>(transport.tempo) / (60.0 * sample_rate_);
			}
			EffectBlock block{.frames = n,
			                  .events = piece_events_.events(),
			                  .transport = piece_transport,
			                  .left = {left + start, n},
			                  .right = {right + start, n}};
			status = inst_.process(block);
		}
		last_status_.store(status, std::memory_order_relaxed);
		return to_clap_status(status);
	}

	/// Param events applied at once by a block of 0 frames (a flush, a load).
	void apply(std::span<const Event> events) {
		if constexpr (kIsEffect) {
			EffectBlock block{.frames = 0, .events = events, .transport = {}, .left = {}, .right = {}};
			std::ignore = inst_.process(block);
		}
		else {
			ProcessOut out{};
			std::ignore = inst_.process({.frames = 0, .events = events}, out);
		}
	}

	void report(const clap_output_events_t* out, uint32_t time) {
		if (out == nullptr) {
			return;
		}
		for (const NoteEnd& end : ends_.ends()) {
			const clap_event_note_t e = to_clap(end, time);
			std::ignore = out->try_push(out, &e.header);
		}
	}

	/// CLAP's params flush: applied now by a block of 0 frames while active, else kept for the next block.
	void flush(const clap_input_events_t* in) {
		flushed_.clear();
		const uint32_t n = in != nullptr ? in->size(in) : 0;
		for (uint32_t i = 0; i < n; ++i) {
			const clap_event_header_t* header = in->get(in, i);
			if (header == nullptr || header->type != CLAP_EVENT_PARAM_VALUE) {
				continue;
			}
			if (std::optional<Event> e = to_ours(*header)) {
				e->offset = 0;
				std::ignore = flushed_.push(*e);
			}
		}
		apply(flushed_.events());
	}

	/// @return The step of @p param's choices @p value names (rounded), or none: a param without choices, or a value
	/// off their range.
	static std::optional<std::size_t> choice_of(const FloatParam& param, double value) {
		if (param.choices.empty() || !std::isfinite(value)) {
			return std::nullopt;
		}
		const double k = std::round(value - static_cast<double>(param.min));
		if (k < 0.0 || k >= static_cast<double>(param.choices.size())) {
			return std::nullopt;
		}
		return static_cast<std::size_t>(k);
	}

	/// Writes @p value to three decimals into @p text (@p size bytes, terminated), in whole-number arithmetic: the
	/// float formatting code is large on the device. @return false when it does not fit.
	static bool format_thousandths(double value, char* text, uint32_t size) {
		const bool negative = value < 0.0;
		const auto scaled = static_cast<uint64_t>(std::llround((negative ? -value : value) * 1000.0));
		std::array<char, 32> buffer{};
		char* end = buffer.data() + buffer.size();
		char* at = end;
		uint64_t thousandths = scaled % 1000;
		for (int d = 0; d < 3; ++d) {
			*--at = static_cast<char>('0' + (thousandths % 10));
			thousandths /= 10;
		}
		*--at = '.';
		uint64_t whole = scaled / 1000;
		do {
			*--at = static_cast<char>('0' + (whole % 10));
			whole /= 10;
		} while (whole != 0);
		if (negative && scaled != 0) {
			*--at = '-';
		}
		const auto length = static_cast<std::size_t>(end - at);
		if (length + 1 > size) {
			return false;
		}
		std::copy(at, end, text);
		text[length] = '\0';
		return true;
	}

	/// Writes @p name into a CLAP name field, cut to fit and terminated.
	template <std::size_t N>
	static void copy_name(std::string_view name, char (&out)[N]) { // NOLINT(*-avoid-c-arrays): CLAP's field
		const auto end = std::ranges::copy(name.substr(0, N - 1), std::begin(out)).out;
		*end = '\0';
	}

	/// The param list a CLAP host reads: the instance's, or while a changed list waits for the host to deactivate
	/// (CLAP lets it change only then), the list as it was.
	[[nodiscard]] std::span<const FloatParam> listed() const {
		if (rescan_all_due_) {
			return frozen_params_;
		}
		return inst_.params();
	}

	[[nodiscard]] const FloatParam* param(clap_id id) const {
		for (const FloatParam& p : listed()) {
			if (p.id.value == id) {
				return &p;
			}
		}
		return nullptr;
	}

	/// clap.state's bytes: `{"state": <the state tree>, "params": {"<id>": <value>, …}}` as JSON. A CLAP host keeps a
	/// plugin's param values in its state; the Deluge's host keeps them itself and reads the state tree alone
	/// (deluge.state-tree). Each value is written as its float's bits, a whole number, so a load restores it bit for
	/// bit without the float formatting and parsing code, which is large on the device.
	bool save(const clap_ostream_t* stream) const {
		auto document = serialization::Value::makeMap();
		document.set("state", Inst::encode(inst_.state(), CodecContext{}));
		auto values = serialization::Value::makeMap();
		for (const FloatParam& p : inst_.params()) {
			values.set(std::to_string(p.id.value),
			           serialization::Value::makeNumber(std::bit_cast<uint32_t>(inst_.value(p.id))));
		}
		document.set("params", std::move(values));
		const std::string text = serialization::write_json(document);
		const char* at = text.data();
		std::size_t left = text.size();
		while (left > 0) {
			const int64_t wrote = stream->write(stream, at, left);
			if (wrote <= 0) {
				return false;
			}
			at += wrote;
			left -= static_cast<std::size_t>(wrote);
		}
		return true;
	}
	bool load(const clap_istream_t* stream) {
		std::string text;
		std::array<char, 1024> chunk{};
		for (;;) {
			const int64_t read = stream->read(stream, chunk.data(), chunk.size());
			if (read < 0) {
				return false;
			}
			if (read == 0) {
				break;
			}
			text.append(chunk.data(), static_cast<std::size_t>(read));
		}
		const std::optional<serialization::Value> document = serialization::parseJson(text);
		const serialization::Value* state = document ? document->find("state") : nullptr;
		if (state == nullptr || !decode(*state, CodecContext{})) {
			return false;
		}
		const serialization::Value* values = document->find("params");
		if (values == nullptr || !values->isMap()) {
			return true;
		}
		flushed_.clear();
		for (const auto& [key, value] : values->entries()) {
			uint32_t id = 0;
			uint32_t bits = 0;
			const std::string* number = serialization::text_of(&value);
			if (std::from_chars(key.data(), key.data() + key.size(), id).ec != std::errc{} || number == nullptr
			    || std::from_chars(number->data(), number->data() + number->size(), bits).ec != std::errc{}) {
				continue;
			}
			std::ignore = flushed_.push(
			    {.offset = 0, .body = ParamValue{.id = ParamId{id}, .value = std::bit_cast<float>(bits)}});
		}
		if (!active_) {
			// No block is processing: the values land now, and the host is told.
			apply(flushed_.events());
			rescan_values();
			return true;
		}
		// The audio thread may be processing: the values go through the mailbox to the start of its next block, which
		// asks for on_main_thread to tell the host.
		free_returned();
		auto* list = new EventList<kMaxBlockEvents>(flushed_); // NOLINT(cppcoreguidelines-owning-memory): the mailbox's
		delete mailbox_.exchange(list, std::memory_order_acq_rel); // NOLINT(cppcoreguidelines-owning-memory)
		return true;
	}

	/// The audio thread: values a load left in the mailbox, applied before the block's events; the list goes back for
	/// the main thread to free, and the host is asked to rescan.
	void take_loaded() {
		if (returned_.load(std::memory_order_acquire) != nullptr) {
			return; // the main thread has not freed the last one: take this one next block
		}
		EventList<kMaxBlockEvents>* list = mailbox_.exchange(nullptr, std::memory_order_acq_rel);
		if (list == nullptr) {
			return;
		}
		apply(list->events());
		returned_.store(list, std::memory_order_release);
		rescan_due_.store(true, std::memory_order_release);
		host_.request_main();
	}

	/// The main thread frees the list the audio thread handed back.
	void free_returned() {
		delete returned_.exchange(nullptr, std::memory_order_acq_rel); // NOLINT(cppcoreguidelines-owning-memory)
	}

	/// Tells the host the param values changed outside processing: CLAP asks a plugin to say so.
	void rescan_values() {
		if (clap_host_ != nullptr && clap_host_->get_extension != nullptr) {
			if (const auto* params =
			        static_cast<const clap_host_params_t*>(clap_host_->get_extension(clap_host_, CLAP_EXT_PARAMS))) {
				params->rescan(clap_host_, CLAP_PARAM_RESCAN_VALUES);
			}
		}
	}

	/// CLAP's on_main_thread: frees what the audio thread handed back, tells the host of loaded values, and gives the
	/// instrument its turn (it frees what it retired).
	void main_thread() {
		free_returned();
		if (rescan_due_.exchange(false, std::memory_order_acq_rel)) {
			rescan_values();
		}
		if constexpr (!kIsEffect) {
			inst_.on_main_thread();
		}
	}
	bool decode(const serialization::Value& value, const CodecContext& context) {
		typename Inst::State state = inst_.state();
		if (!Inst::decode(value, state, context)) {
			return false;
		}
		const uint64_t before = params_signature();
		const std::vector<FloatParam> was{inst_.params().begin(), inst_.params().end()};
		if (!inst_.set_state(state)) {
			return false;
		}
		if (params_signature() != before) {
			// CLAP lets a plugin change its param list only while deactivated: an active one asks for a restart and
			// rescans when the host deactivates it
			if (active_) {
				if (!rescan_all_due_) {
					frozen_params_ = was; // what the host was told, until it deactivates
				}
				rescan_all_due_ = true;
				if (clap_host_ != nullptr && clap_host_->request_restart != nullptr) {
					clap_host_->request_restart(clap_host_);
				}
			}
			else {
				rescan_all();
			}
		}
		return true;
	}

	/// The param list as one word (FNV-1a over each param's id, range, default, flags, space, scope and name): a
	/// changed list changes it.
	[[nodiscard]] uint64_t params_signature() const {
		uint64_t h = 0xcbf29ce484222325ULL;
		const auto mix = [&h](uint64_t word) {
			for (int b = 0; b < 8; ++b) {
				h ^= (word >> (8 * b)) & 0xFFU;
				h *= 0x100000001b3ULL;
			}
		};
		for (const FloatParam& p : inst_.params()) {
			mix(p.id.value);
			mix(std::bit_cast<uint32_t>(p.min));
			mix(std::bit_cast<uint32_t>(p.max));
			mix(std::bit_cast<uint32_t>(p.default_value));
			mix(p.flags.bits | (static_cast<uint64_t>(p.space) << 16U) | (static_cast<uint64_t>(p.scope) << 24U));
			for (const char c : p.name) {
				mix(static_cast<uint8_t>(c));
			}
		}
		return h;
	}

	/// Tells the host the param list changed (deactivated only).
	void rescan_all() {
		rescan_all_due_ = false;
		frozen_params_.clear();
		if (clap_host_ != nullptr && clap_host_->get_extension != nullptr) {
			if (const auto* params =
			        static_cast<const clap_host_params_t*>(clap_host_->get_extension(clap_host_, CLAP_EXT_PARAMS))) {
				params->rescan(clap_host_, CLAP_PARAM_RESCAN_ALL);
			}
		}
	}

	const void* extension(const char* id) {
		if (std::strcmp(id, CLAP_EXT_PARAMS) == 0) {
			return &kParams;
		}
		if (std::strcmp(id, CLAP_EXT_STATE) == 0) {
			return &kState;
		}
		if (std::strcmp(id, kStateTreeExt) == 0) {
			return &kStateTree;
		}
		if constexpr (kIsEffect) {
			if (std::strcmp(id, CLAP_EXT_AUDIO_PORTS) == 0) {
				return &kEffectAudioPorts;
			}
			if (std::strcmp(id, CLAP_EXT_TAIL) == 0) {
				return &kTail;
			}
			if (std::strcmp(id, kEffectCostExt) == 0) {
				return effect_cost_table();
			}
		}
		else {
			if (std::strcmp(id, CLAP_EXT_AUDIO_PORTS) == 0) {
				return &kAudioPorts;
			}
			if (std::strcmp(id, CLAP_EXT_NOTE_PORTS) == 0) {
				return &kNotePorts;
			}
			if (std::strcmp(id, kBudgetExt) == 0) {
				return budget_table();
			}
		}
		return nullptr;
	}

	static constexpr clap_plugin_params_t kParams{
	    .count = [](const clap_plugin_t* p) { return static_cast<uint32_t>(self(p).listed().size()); },
	    .get_info =
	        [](const clap_plugin_t* p, uint32_t index, clap_param_info_t* info) {
		        const std::span<const FloatParam> all = self(p).listed();
		        if (index >= all.size()) {
			        return false;
		        }
		        const FloatParam& param = all[index];
		        *info = clap_param_info_t{};
		        info->id = param.id.value;
		        // A setting picks code (a kind): saved, stepped by hand, never automated
		        info->flags = param.flags.has(ParamFlag::Setting) ? 0U : CLAP_PARAM_IS_AUTOMATABLE;
		        if (param.flags.has(ParamFlag::Stepped)) {
			        info->flags |= CLAP_PARAM_IS_STEPPED;
		        }
		        if (param.flags.has(ParamFlag::Enum)) {
			        info->flags |= CLAP_PARAM_IS_ENUM; // a host can offer its named steps as a list
		        }
		        copy_name(param.name, info->name);
		        info->min_value = static_cast<double>(param.min);
		        info->max_value = static_cast<double>(param.max);
		        info->default_value = static_cast<double>(param.default_value);
		        return true;
	        },
	    .get_value =
	        [](const clap_plugin_t* p, clap_id id, double* value) {
		        if (self(p).param(id) == nullptr) {
			        return false;
		        }
		        *value = static_cast<double>(self(p).inst_.value(ParamId{id}));
		        return true;
	        },
	    .value_to_text =
	        [](const clap_plugin_t* p, clap_id id, double value, char* text, uint32_t size) {
		        const FloatParam* param = self(p).param(id);
		        if (param == nullptr) {
			        return false;
		        }
		        if (const std::optional<std::size_t> k = choice_of(*param, value)) {
			        const std::string_view name = param->choices[*k];
			        if (name.size() + 1 > size) {
				        return false;
			        }
			        std::memcpy(text, name.data(), name.size());
			        text[name.size()] = '\0';
			        return true;
		        }
		        return format_thousandths(value, text, size);
	        },
	    .text_to_value =
	        [](const clap_plugin_t* p, clap_id id, const char* text, double* value) {
		        const FloatParam* param = self(p).param(id);
		        if (param == nullptr) {
			        return false;
		        }
		        // A choice by its name, in any case; else a number
		        for (std::size_t k = 0; k < param->choices.size(); ++k) {
			        const std::string_view name = param->choices[k];
			        if (std::strlen(text) == name.size()
			            && std::equal(name.begin(), name.end(), text, [](char a, char b) {
				               return std::tolower(static_cast<unsigned char>(a))
				                      == std::tolower(static_cast<unsigned char>(b));
			               })) {
				        *value = static_cast<double>(param->min) + static_cast<double>(k);
				        return true;
			        }
		        }
		        char* end = nullptr;
		        *value = std::strtod(text, &end);
		        return end != text;
	        },
	    .flush = [](const clap_plugin_t* p, const clap_input_events_t* in,
	                const clap_output_events_t* /*out*/) { self(p).flush(in); },
	};
	static constexpr clap_plugin_state_t kState{
	    .save = [](const clap_plugin_t* p, const clap_ostream_t* stream) { return self(p).save(stream); },
	    .load = [](const clap_plugin_t* p, const clap_istream_t* stream) { return self(p).load(stream); },
	};
	static constexpr clap_plugin_audio_ports_t kAudioPorts{
	    .count = [](const clap_plugin_t* /*p*/, bool is_input) { return is_input ? 0U : 1U; },
	    .get =
	        [](const clap_plugin_t* /*p*/, uint32_t index, bool is_input, clap_audio_port_info_t* info) {
		        if (is_input || index != 0) {
			        return false;
		        }
		        *info = clap_audio_port_info_t{};
		        info->id = 0;
		        copy_name("Main", info->name);
		        info->flags = CLAP_AUDIO_PORT_IS_MAIN;
		        info->channel_count = 2;
		        info->port_type = CLAP_PORT_STEREO;
		        info->in_place_pair = CLAP_INVALID_ID;
		        return true;
	        },
	};
	/// An effect's ports: one stereo input and one stereo output, both main, each the other's in-place pair.
	static constexpr clap_plugin_audio_ports_t kEffectAudioPorts{
	    .count = [](const clap_plugin_t* /*p*/, bool /*is_input*/) { return 1U; },
	    .get =
	        [](const clap_plugin_t* /*p*/, uint32_t index, bool is_input, clap_audio_port_info_t* info) {
		        if (index != 0) {
			        return false;
		        }
		        *info = clap_audio_port_info_t{};
		        info->id = is_input ? 0 : 1;
		        copy_name(is_input ? "In" : "Out", info->name);
		        info->flags = CLAP_AUDIO_PORT_IS_MAIN;
		        info->channel_count = 2;
		        info->port_type = CLAP_PORT_STEREO;
		        info->in_place_pair = is_input ? 1 : 0;
		        return true;
	        },
	};
	/// An effect's cost a sample; a function, so an instrument never instantiates it.
	static const DelugeEffectCost* effect_cost_table() {
		static constexpr DelugeEffectCost kEffectCost{
		    .cost_per_sample = [](const clap_plugin_t* p) { return self(p).inst_.cost_per_sample(); },
		};
		return &kEffectCost;
	}
	/// An effect's tail: endless while its last block rang (Tail), else none.
	static constexpr clap_plugin_tail_t kTail{
	    .get =
	        [](const clap_plugin_t* p) {
		        return self(p).last_status_.load(std::memory_order_relaxed) == Status::Tail
		                   ? static_cast<uint32_t>(INT32_MAX)
		                   : 0U;
	        },
	};
	static constexpr clap_plugin_note_ports_t kNotePorts{
	    .count = [](const clap_plugin_t* /*p*/, bool is_input) { return is_input ? 1U : 0U; },
	    .get =
	        [](const clap_plugin_t* /*p*/, uint32_t index, bool is_input, clap_note_port_info_t* info) {
		        if (!is_input || index != 0) {
			        return false;
		        }
		        *info = clap_note_port_info_t{};
		        info->id = 0;
		        info->supported_dialects = CLAP_NOTE_DIALECT_CLAP | CLAP_NOTE_DIALECT_MIDI;
		        info->preferred_dialect = CLAP_NOTE_DIALECT_CLAP;
		        copy_name("Notes", info->name);
		        return true;
	        },
	};
	/// An instrument's budget table; a function, so an effect never instantiates it.
	static const DelugeBudget* budget_table() {
		static constexpr DelugeBudget kBudget{
		    .marginal_cost = [](const clap_plugin_t* p) { return self(p).inst_.marginal_cost(); },
		    .cull_rating =
		        [](const clap_plugin_t* p, bool skip, uint32_t* rating) {
			        const std::optional<uint32_t> r = self(p).inst_.cull_rating(skip);
			        if (!r) {
				        return false;
			        }
			        *rating = *r;
			        return true;
		        },
		    .cull = [](const clap_plugin_t* p, uint8_t kind) { self(p).inst_.cull(static_cast<CullKind>(kind)); },
		    .voice_count = [](const clap_plugin_t* p) { return self(p).inst_.voice_count(); },
		};
		return &kBudget;
	}
	static constexpr DelugeStateTree kStateTree{
	    .encode =
	        [](const clap_plugin_t* p, serialization::Value* out, const CodecContext* context) {
		        *out = Inst::encode(self(p).inst_.state(), *context);
		        return true;
	        },
	    .decode = [](const clap_plugin_t* p, const serialization::Value* in,
	                 const CodecContext* context) { return self(p).decode(*in, *context); },
	};

	clap_plugin_t plugin_{};
	const clap_host_t* clap_host_;
	ClapHost host_;
	Inst inst_{};
	bool active_ = false;
	bool processing_ = false;
	uint32_t piece_ = kMaxPiece;
	double sample_rate_ = 44100.0; ///< The activated rate, to move a transport on through a block's pieces.
	EventList<kMaxBlockEvents> events_;
	EventList<kMaxBlockEvents> piece_events_;
	/// A load's values while active: the main thread posts a list, the audio thread takes it at a block's start and
	/// hands it back through returned_ for the main thread to free.
	std::atomic<EventList<kMaxBlockEvents>*> mailbox_{nullptr};
	std::atomic<EventList<kMaxBlockEvents>*> returned_{nullptr};
	std::atomic<bool> rescan_due_{false}; ///< Loaded values landed: on_main_thread tells the host.
	bool rescan_all_due_ = false; ///< The param list changed while active: rescanned once deactivated (main thread).
	std::vector<FloatParam> frozen_params_; ///< The list the host was told, while rescan_all_due_ (main thread).
	EventList<kMaxBlockEvents> flushed_;    ///< A params flush's events (main thread; never while processing).
	NoteEnds<64> ends_;
	std::atomic<Status> last_status_{Status::Sleep}; ///< An effect's last block's, for the tail extension.
	uint32_t dropped_ = 0;                           ///< Events past kMaxBlockEvents, for a debugger.
};

/// @brief A new plugin over I<ClapHost>, for @p host, described by @p descriptor (which must outlive it). The host
/// calls its init next, as CLAP's factory create is followed; destroy deletes it.
template <template <class> class I>
[[nodiscard]] const clap_plugin_t* make_plugin(const clap_host_t* host, const clap_plugin_descriptor_t* descriptor) {
	return (new ClapPlugin<I>(host, descriptor))->plugin();
}

} // namespace deluge::plugin::clap
