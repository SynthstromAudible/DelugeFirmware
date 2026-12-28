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

#include "bench/cases.h"

#include "effects/kinds/svf.h"
#include "memory/heaps.h"
#include "memory/plugin_memory.h"
#include "plugin/clap/clap_host.h"
#include "plugin/clap/ext/memory.h"
#include "plugin/clap/hosted.h"
#include "plugin/clap/make_plugin.h"

#include <clap/host.h>
#include <clap/version.h>

import std.compat;
#include <libdeluge/system.h>
import deluge.instruments.modern.audio.layers;
import deluge.instruments.modern.audio.matrix;
import deluge.instruments.modern.audio.rows;
import deluge.instruments.modern.codec;
import deluge.instruments.modern.instrument;
import deluge.instruments.modern.state;
import deluge.base.contract;
using namespace deluge::site::literals;

namespace deluge::bench {

namespace {

using instruments::modern::instrument::ModernInstrument;

/// Samples rendered at setup, into the envelope's sustain (as float_pool_cases.cpp's cases).
constexpr std::size_t kSustainSamples = 8192;

/// @brief The bench's host: memory from the app's heaps at the alignment asked (fast is on-chip, else SDRAM), every
/// note admitted, a counting clock, no resources.
struct BenchHost {
	void admit(uint32_t /*cycles*/) {}
	[[nodiscard]] int32_t direness() const { return 0; }
	[[nodiscard]] uint32_t clock() const { return ++tick; }
	[[nodiscard]] void* allocate(std::size_t bytes, std::size_t align, plugin::Placement where) {
		return memory::pluginMemory().allocate(bytes, align, where);
	}
	void free(void* p) { memory::pluginMemory().free(p); }
	/// @brief A layer's per-voice lines found no on-chip room and came from SDRAM: said in the capture's log.
	void note_spill(std::size_t /*layer*/, std::size_t /*bytes*/) {
		deluge_log("bench: float lines spilled to SDRAM\n");
	}
	void request_main() {}
	[[nodiscard]] plugin::ResourceHandle request(plugin::ResourceKind /*kind*/, std::string_view /*path*/) {
		return plugin::kNoResource;
	}
	void release(plugin::ResourceHandle /*handle*/) {}
	[[nodiscard]] const void* view(plugin::ResourceHandle /*handle*/) const { return nullptr; }
	mutable uint32_t tick = 0;
};

/// @brief The same host as a clap_host_t: deluge.memory only (no budget: the adapter admits every note).
const plugin::clap::DelugeMemory kBenchMemory{
    .allocate = [](const clap_host_t* /*h*/, size_t bytes, size_t align, uint8_t placement) -> void* {
	    return memory::pluginMemory().allocate(bytes, align, static_cast<plugin::Placement>(placement));
    },
    .free = [](const clap_host_t* /*h*/, void* p) { memory::pluginMemory().free(p); },
};
const clap_host_t kBenchClapHost{.clap_version = CLAP_VERSION,
                                 .host_data = nullptr,
                                 .name = "bench",
                                 .vendor = "deluge",
                                 .url = "",
                                 .version = "1",
                                 .get_extension = [](const clap_host_t* /*h*/, const char* id) -> const void* {
	                                 return std::strcmp(id, plugin::clap::kMemoryExt) == 0 ? &kBenchMemory : nullptr;
                                 },
                                 .request_restart = [](const clap_host_t* /*h*/) {},
                                 .request_process = [](const clap_host_t* /*h*/) {},
                                 .request_callback = [](const clap_host_t* /*h*/) {}};
constexpr clap_plugin_descriptor_t kDescriptor{.clap_version = CLAP_VERSION,
                                               .id = "deluge.float-instrument",
                                               .name = "Float",
                                               .vendor = "deluge",
                                               .url = "",
                                               .manual_url = "",
                                               .support_url = "",
                                               .version = "1",
                                               .description = "",
                                               .features = nullptr};

using Direct = ModernInstrument<BenchHost>;

/// The float_pool_warp list's PLAIN sound: osc 1 a saw with FM phase from osc 2 and a fold, osc 2 a triangle.
[[nodiscard]] Direct::State plain_state() {
	using dsp::fp::warp::Mode;
	using dsp::fp::warp::Shape;
	instruments::modern::audio::pool::WarpSound s;
	s.osc[0] = {.shape = Shape::SAW,
	            .slots = {instruments::modern::audio::pool::WarpSlotSound{.mode = Mode::FM_PHASE},
	                      instruments::modern::audio::pool::WarpSlotSound{.mode = Mode::FOLD}}};
	s.osc[1] = {.shape = Shape::TRIANGLE};
	Direct::State state;
	state.layers[0].engine = s;
	state.layers[0].polyphony = 4;
	return state;
}

/// The plain state with 16 cables (its two, ENV 1 and velocity onto the gain, and 14): every kind of source, a depth
/// cable, an LFO on level.
[[nodiscard]] Direct::State matrix_state() {
	namespace matrix = instruments::modern::audio::matrix;
	using instruments::modern::audio::rows::WarpParam;
	const auto param = [](WarpParam p) { return static_cast<uint16_t>(p); };
	Direct::State state = plain_state();
	auto& layer = state.layers[0];
	const std::array<matrix::Cable, 14> cables{{
	    {.source = matrix::Source::Lfo1, .target = param(WarpParam::Cutoff), .slot = 1},
	    {.source = matrix::Source::Lfo2,
		 .target = static_cast<uint16_t>(instruments::modern::state::kLevelParam),
		 .slot = 2},
	    {.source = matrix::Source::Lfo3, .target = param(WarpParam::Slot1aDepth), .slot = 3},
	    {.source = matrix::Source::Lfo4,
		 .target = static_cast<uint16_t>(instruments::modern::state::kPanParam),
		 .slot = 4},
	    {.source = matrix::Source::Macro1, .to_depth = true, .target = 1, .slot = 5},
	    {.source = matrix::Source::Note, .target = param(WarpParam::Cutoff), .slot = 6},
	    {.source = matrix::Source::MpeX, .target = param(WarpParam::Osc2Transpose), .slot = 7},
	    {.source = matrix::Source::Random, .target = param(WarpParam::Slot1bDepth), .slot = 8},
	    {.source = matrix::Source::Macro2,
		 .target = static_cast<uint16_t>(instruments::modern::state::kLfoRateParam),
		 .slot = 9},
	    {.source = matrix::Source::Velocity, .target = param(WarpParam::Resonance), .slot = 10},
	    {.source = matrix::Source::MpeZ,
		 .target = static_cast<uint16_t>(instruments::modern::state::kLevelParam),
		 .slot = 11},
	    {.source = matrix::Source::Unison,
		 .target = static_cast<uint16_t>(instruments::modern::state::kPanParam),
		 .slot = 12},
	    {.source = matrix::Source::Macro3, .target = param(WarpParam::NoiseLevel), .slot = 13},
	    {.source = matrix::Source::Lfo1, .target = param(WarpParam::Osc1Level), .slot = 14, .curve = 0.5f},
	}};
	for (const matrix::Cable& c : cables) {
		layer.cables[layer.cable_count++] = c;
	}
	return state;
}

/// The plain state with ENV 2 to 4 (per note) on the cutoff, a slot's depth and the pan, and velocity onto ENV 1's
/// attack.
[[nodiscard]] Direct::State envelope_state() {
	namespace matrix = instruments::modern::audio::matrix;
	using instruments::modern::audio::rows::WarpParam;
	Direct::State state = plain_state();
	auto& layer = state.layers[0];
	const std::array<matrix::Cable, 4> cables{{
	    {.source = matrix::Source::Env2, .target = static_cast<uint16_t>(WarpParam::Cutoff), .slot = 1},
	    {.source = matrix::Source::Env3, .target = static_cast<uint16_t>(WarpParam::Slot1aDepth), .slot = 2},
	    {.source = matrix::Source::Env4,
		 .target = static_cast<uint16_t>(instruments::modern::state::kPanParam),
		 .slot = 3},
	    {.source = matrix::Source::Velocity,
		 .target = static_cast<uint16_t>(instruments::modern::state::kEnvParam),
		 .slot = 4},
	}};
	for (const matrix::Cable& c : cables) {
		layer.cables[layer.cable_count++] = c;
	}
	return state;
}

/// The envelope state's depths: each cable's a little.
[[nodiscard]] std::array<plugin::Event, 4> envelope_params() {
	std::array<plugin::Event, 4> out{};
	for (uint32_t k = 0; k < 4; ++k) {
		out[k] = {.offset = 0,
		          .body = plugin::ParamValue{.id = plugin::ParamId{instruments::modern::state::kDepthParam + 1 + k},
		                                     .value = 0.1f}};
	}
	return out;
}

/// The matrix state's depth and macro params: its cables' slots a little, every macro half way.
[[nodiscard]] std::array<plugin::Event, 18> matrix_params() {
	std::array<plugin::Event, 18> out{};
	for (uint32_t k = 0; k < 14; ++k) {
		out[k] = {.offset = 0,
		          .body = plugin::ParamValue{.id = plugin::ParamId{instruments::modern::state::kDepthParam + 1 + k},
		                                     .value = 0.1f}};
	}
	for (uint32_t k = 0; k < 4; ++k) {
		out[14 + k] = {.offset = 0,
		               .body = plugin::ParamValue{.id = plugin::ParamId{instruments::modern::state::kMacroParam + k},
		                                          .value = 0.5f}};
	}
	return out;
}

/// The params set as the pool cases' controls set theirs: the slots' depths and the oscillators' levels.
[[nodiscard]] std::array<plugin::Event, 4> params() {
	const auto value = [](instruments::modern::audio::rows::WarpParam p, float v) {
		return plugin::Event{.offset = 0,
		                     .body = plugin::ParamValue{.id = plugin::ParamId{static_cast<uint32_t>(p)}, .value = v}};
	};
	return {value(instruments::modern::audio::rows::WarpParam::Slot1aDepth, 0.6f),
	        value(instruments::modern::audio::rows::WarpParam::Slot1bDepth, 0.3f),
	        value(instruments::modern::audio::rows::WarpParam::Osc1Level, 0.6f),
	        value(instruments::modern::audio::rows::WarpParam::Osc2Level, 0.4f)};
}

/// The plain state with one post-sum slot of @p kind, id 1.
[[nodiscard]] Direct::State slot_state(const char* kind) {
	Direct::State state = plain_state();
	state.layers[0].slots.slots[0] = {.id = 1, .kind = kind};
	state.layers[0].slots.count = 1;
	state.layers[0].slots.next_id = 2;
	return state;
}

/// The SVF slot's cutoff: low-pass at 1.2 kHz, the fused case's too.
constexpr float kSvfCutoff = 1200.f;

/// The state a case's load plays.
[[nodiscard]] Direct::State state_for(InstrumentLoad load) {
	switch (load) {
	case InstrumentLoad::MATRIX:
		return matrix_state();
	case InstrumentLoad::ENVELOPES:
		return envelope_state();
	case InstrumentLoad::SVF_SLOT:
		return slot_state("deluge.fx.svf");
	case InstrumentLoad::STRING_SLOT:
		return slot_state("deluge.fx.string");
	case InstrumentLoad::MODAL_SLOT:
		return slot_state("deluge.fx.modal");
	case InstrumentLoad::PLAIN:
	case InstrumentLoad::SVF_FUSED:
	default:
		return plain_state();
	}
}

BenchHost bench_host;
/// The fused case's SVF, run by hand on the instrument's output.
std::optional<effects::kinds::SvfFx<BenchHost>> fused_svf;
/// The direct cases' instrument, made in the app's heap (as a host makes one), not in static storage: the object holds
/// its generations' states and its note map, more than the bench image's on-chip RAM has room for.
Direct* direct_instrument = nullptr;

void drop_direct() {
	if (direct_instrument != nullptr) {
		direct_instrument->deactivate();
		std::destroy_at(direct_instrument);
		memory::dealloc(direct_instrument);
		direct_instrument = nullptr;
	}
}

Direct& make_direct() {
	drop_direct();
	direct_instrument = std::construct_at(static_cast<Direct*>(memory::alloc_fast(sizeof(Direct), alignof(Direct))));
	return *direct_instrument;
}
std::optional<plugin::clap::Hosted> hosted_storage;
alignas(16) std::array<float, kMaxBlock> out_left{};
alignas(16) std::array<float, kMaxBlock> out_right{};

/// The setup's events: the params (and the matrix's or the envelopes'), then kParts notes (keys 60 …).
template <std::size_t kParts, InstrumentLoad kLoad>
[[nodiscard]] plugin::EventList<32> setup_events() {
	plugin::EventList<32> list;
	for (const plugin::Event& e : params()) {
		std::ignore = list.push(e);
	}
	if constexpr (kLoad == InstrumentLoad::MATRIX) {
		for (const plugin::Event& e : matrix_params()) {
			std::ignore = list.push(e);
		}
	}
	if constexpr (kLoad == InstrumentLoad::ENVELOPES) {
		for (const plugin::Event& e : envelope_params()) {
			std::ignore = list.push(e);
		}
	}
	if constexpr (kLoad == InstrumentLoad::SVF_SLOT) {
		std::ignore = list.push(
		    {.offset = 0,
			 .body = plugin::ParamValue{.id = plugin::ParamId{instruments::modern::audio::layers::slot_param_id(1, 1)},
			                            .value = kSvfCutoff}});
	}
	for (std::size_t p = 0; p < kParts; ++p) {
		std::ignore = list.push(
		    {.offset = 0,
			 .body = plugin::NoteOn{.note_id = static_cast<plugin::NoteId>(p), .key = static_cast<int16_t>(60 + p)}});
	}
	return list;
}

} // namespace

template <std::size_t kParts, bool kViaClap, InstrumentLoad kLoad>
void FloatInstrumentCase<kParts, kViaClap, kLoad>::setup(std::size_t n) {
	flush_.enable();
	[[maybe_unused]] const auto flush = FloatBenchFlush::scope();
	const plugin::EventList<32> events = setup_events<kParts, kLoad>();
	const Direct::State state = state_for(kLoad);
	if constexpr (kViaClap) {
		drop_direct();
		hosted_storage.reset();
		hosted_storage.emplace(
		    *plugin::clap::Hosted::adopt(plugin::clap::make_plugin<ModernInstrument>(&kBenchClapHost, &kDescriptor)));
		plugin::clap::ClapPlugin<ModernInstrument>::of(hosted_storage->plugin()).instrument().set_state(state);
		deluge::contract::audit(
		    instruments::modern::codec::matrix_takes<instruments::modern::audio::rows::WarpRow>(state),
		    "the matrix takes the case's cables"_f);
		std::ignore = hosted_storage->activate(44100.0, 1, static_cast<uint32_t>(n));
		std::ignore = hosted_storage->start();
		std::ignore = hosted_storage->process(static_cast<uint32_t>(n), events.events(), std::span{out_left}.first(n),
		                                      std::span{out_right}.first(n), nullptr);
		for (std::size_t done = n; done < kSustainSamples; done += n) {
			std::ignore = hosted_storage->process(static_cast<uint32_t>(n), {}, std::span{out_left}.first(n),
			                                      std::span{out_right}.first(n), nullptr);
		}
	}
	else {
		hosted_storage.reset();
		Direct& inst = make_direct();
		const bool taken = inst.set_state(state);
		deluge::contract::audit(taken, "the matrix takes the case's cables"_f);
		std::ignore = taken;
		std::ignore = inst.activate({.sample_rate = 44100.f, .max_block = static_cast<uint32_t>(n)}, bench_host);
		inst.start_processing();
		plugin::ProcessOut out{.left = std::span{out_left}.first(n), .right = std::span{out_right}.first(n)};
		std::ignore = inst.process({.frames = static_cast<uint32_t>(n), .events = events.events()}, out);
		for (std::size_t done = n; done < kSustainSamples; done += n) {
			std::ignore = inst.process({.frames = static_cast<uint32_t>(n)}, out);
		}
		if constexpr (kLoad == InstrumentLoad::SVF_FUSED) {
			fused_svf.reset();
			fused_svf.emplace();
			std::ignore =
			    fused_svf->activate({.sample_rate = 44100.f, .max_block = static_cast<uint32_t>(n)}, bench_host);
			const std::array<plugin::Event, 1> cutoff{plugin::Event{
			    .offset = 0,
			    .body = plugin::ParamValue{.id = effects::kinds::SvfFx<BenchHost>::kCutoff, .value = kSvfCutoff}}};
			plugin::EffectBlock block{.frames = static_cast<uint32_t>(n),
			                          .events = cutoff,
			                          .transport = {},
			                          .left = std::span{out_left}.first(n),
			                          .right = std::span{out_right}.first(n)};
			std::ignore = fused_svf->process(block);
		}
	}
}

template <std::size_t kParts, bool kViaClap, InstrumentLoad kLoad>
void FloatInstrumentCase<kParts, kViaClap, kLoad>::block(std::size_t n) {
	[[maybe_unused]] const auto flush = flush_.scope();
	if constexpr (kViaClap) {
		std::ignore = hosted_storage->process(static_cast<uint32_t>(n), {}, std::span{out_left}.first(n),
		                                      std::span{out_right}.first(n), nullptr);
	}
	else {
		plugin::ProcessOut out{.left = std::span{out_left}.first(n), .right = std::span{out_right}.first(n)};
		std::ignore = direct_instrument->process({.frames = static_cast<uint32_t>(n)}, out);
		if constexpr (kLoad == InstrumentLoad::SVF_FUSED) {
			plugin::EffectBlock fused{.frames = static_cast<uint32_t>(n),
			                          .events = {},
			                          .transport = {},
			                          .left = std::span{out_left}.first(n),
			                          .right = std::span{out_right}.first(n)};
			std::ignore = fused_svf->process(fused);
		}
	}
}

template class FloatInstrumentCase<1, true>;
template class FloatInstrumentCase<4, true>;
template class FloatInstrumentCase<4, false>;
template class FloatInstrumentCase<4, false, InstrumentLoad::MATRIX>;
template class FloatInstrumentCase<4, false, InstrumentLoad::ENVELOPES>;
template class FloatInstrumentCase<4, false, InstrumentLoad::SVF_SLOT>;
template class FloatInstrumentCase<4, false, InstrumentLoad::SVF_FUSED>;
template class FloatInstrumentCase<4, false, InstrumentLoad::STRING_SLOT>;
template class FloatInstrumentCase<4, false, InstrumentLoad::MODAL_SLOT>;

} // namespace deluge::bench
