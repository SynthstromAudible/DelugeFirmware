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

#include "instruments/float/float_instrument.h"
#include "instruments/float/rows/warp_row.h"
#include "memory/heaps.h"
#include "plugin/clap/clap_host.h"
#include "plugin/clap/ext/memory.h"
#include "plugin/clap/hosted.h"
#include "plugin/clap/make_plugin.h"

#include <clap/host.h>
#include <clap/version.h>

#include <array>
#include <cassert>
#include <cstring>
#include <memory>
#include <optional>

namespace deluge::bench {

namespace {

namespace ifp = instruments::fp;

/// Samples rendered at setup, into the envelope's sustain (as float_pool_cases.cpp's cases).
constexpr std::size_t kSustainSamples = 8192;

/// @brief The bench's host: memory from the app's heaps at the alignment asked (fast is on-chip, else SDRAM), every
/// note admitted, a counting clock, no resources.
struct BenchHost {
	void admit(uint32_t /*cycles*/) {}
	[[nodiscard]] int32_t direness() const { return 0; }
	[[nodiscard]] uint32_t clock() const { return ++tick; }
	[[nodiscard]] void* allocate(std::size_t bytes, std::size_t align, plugin::Placement where) {
		return where == plugin::Placement::FAST ? memory::alloc_fast(bytes, align) : memory::alloc_sdram(bytes, align);
	}
	void free(void* p) { memory::dealloc(p); }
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
	    return placement == static_cast<uint8_t>(plugin::Placement::FAST) ? memory::alloc_fast(bytes, align)
	                                                                      : memory::alloc_sdram(bytes, align);
    },
    .free = [](const clap_host_t* /*h*/, void* p) { memory::dealloc(p); },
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

template <class H>
using WarpInstrument = ifp::FloatInstrument<H, ifp::WarpRow>;
using Direct = WarpInstrument<BenchHost>;

/// The float_pool_warp list's PLAIN sound: osc 1 a saw with FM phase from osc 2 and a fold, osc 2 a triangle.
[[nodiscard]] Direct::State plain_state() {
	using dsp::fp::warp::Mode;
	using dsp::fp::warp::Shape;
	synth::fp::WarpSound s;
	s.osc[0] = {
	    .shape = Shape::SAW,
	    .slots = {synth::fp::WarpSlotSound{.mode = Mode::FM_PHASE}, synth::fp::WarpSlotSound{.mode = Mode::FOLD}}};
	s.osc[1] = {.shape = Shape::TRIANGLE};
	Direct::State state;
	state.layers[0].engine = s;
	state.layers[0].polyphony = 4;
	return state;
}

/// The plain state with 16 cables: every kind of source, a depth cable, an LFO on level.
[[nodiscard]] Direct::State matrix_state() {
	namespace mf = synth::matrix_float;
	using ifp::WarpParam;
	const auto param = [](WarpParam p) { return static_cast<uint16_t>(p); };
	Direct::State state = plain_state();
	auto& layer = state.layers[0];
	const std::array<mf::Cable, 15> cables{{
	    {.source = mf::Source::LFO_1, .target = param(WarpParam::CUTOFF), .slot = 1},
	    {.source = mf::Source::LFO_2, .target = static_cast<uint16_t>(ifp::kLevelParam), .slot = 2},
	    {.source = mf::Source::LFO_3, .target = param(WarpParam::SLOT1A_DEPTH), .slot = 3},
	    {.source = mf::Source::LFO_4, .target = static_cast<uint16_t>(ifp::kPanParam), .slot = 4},
	    {.source = mf::Source::MACRO_1, .to_depth = true, .target = 1, .slot = 5},
	    {.source = mf::Source::NOTE, .target = param(WarpParam::CUTOFF), .slot = 6},
	    {.source = mf::Source::MPE_X, .target = param(WarpParam::OSC2_TRANSPOSE), .slot = 7},
	    {.source = mf::Source::RANDOM, .target = param(WarpParam::SLOT1B_DEPTH), .slot = 8},
	    {.source = mf::Source::MACRO_2, .target = static_cast<uint16_t>(ifp::kLfoRateParam), .slot = 9},
	    {.source = mf::Source::VELOCITY, .target = param(WarpParam::RESONANCE), .slot = 10},
	    {.source = mf::Source::MPE_Z, .target = static_cast<uint16_t>(ifp::kLevelParam), .slot = 11},
	    {.source = mf::Source::UNISON, .target = static_cast<uint16_t>(ifp::kPanParam), .slot = 12},
	    {.source = mf::Source::MACRO_3, .target = param(WarpParam::NOISE_LEVEL), .slot = 13},
	    {.source = mf::Source::LFO_1, .target = param(WarpParam::OSC1_LEVEL), .slot = 14, .curve = 0.5f},
	    {.source = mf::Source::MACRO_4, .to_depth = true, .target = 2, .slot = 15},
	}};
	for (const mf::Cable& c : cables) {
		layer.cables[layer.cable_count++] = c;
	}
	return state;
}

/// The matrix state's depth and macro params: every slot a little, every macro half way.
[[nodiscard]] std::array<plugin::Event, 19> matrix_params() {
	std::array<plugin::Event, 19> out{};
	for (uint32_t k = 0; k < 15; ++k) {
		out[k] = {.offset = 0,
		          .body = plugin::ParamValue{.id = plugin::ParamId{ifp::kDepthParam + 1 + k}, .value = 0.1f}};
	}
	for (uint32_t k = 0; k < 4; ++k) {
		out[15 + k] = {.offset = 0,
		               .body = plugin::ParamValue{.id = plugin::ParamId{ifp::kMacroParam + k}, .value = 0.5f}};
	}
	return out;
}

/// The params set as the pool cases' controls set theirs: the slots' depths and the oscillators' levels.
[[nodiscard]] std::array<plugin::Event, 4> params() {
	const auto value = [](ifp::WarpParam p, float v) {
		return plugin::Event{.offset = 0,
		                     .body = plugin::ParamValue{.id = plugin::ParamId{static_cast<uint32_t>(p)}, .value = v}};
	};
	return {value(ifp::WarpParam::SLOT1A_DEPTH, 0.6f), value(ifp::WarpParam::SLOT1B_DEPTH, 0.3f),
	        value(ifp::WarpParam::OSC1_LEVEL, 0.6f), value(ifp::WarpParam::OSC2_LEVEL, 0.4f)};
}

BenchHost bench_host;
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

/// The setup's events: the params (and the matrix's with kMatrix), then kParts notes (keys 60 …).
template <std::size_t kParts, bool kMatrix>
[[nodiscard]] plugin::EventList<32> setup_events() {
	plugin::EventList<32> list;
	for (const plugin::Event& e : params()) {
		std::ignore = list.push(e);
	}
	if constexpr (kMatrix) {
		for (const plugin::Event& e : matrix_params()) {
			std::ignore = list.push(e);
		}
	}
	for (std::size_t p = 0; p < kParts; ++p) {
		std::ignore = list.push(
		    {.offset = 0,
		     .body = plugin::NoteOn{.note_id = static_cast<plugin::NoteId>(p), .key = static_cast<int16_t>(60 + p)}});
	}
	return list;
}

} // namespace

template <std::size_t kParts, bool kViaClap, bool kMatrix>
void FloatInstrumentCase<kParts, kViaClap, kMatrix>::setup(std::size_t n) {
	flush_.enable();
	[[maybe_unused]] const auto flush = FloatBenchFlush::scope();
	const plugin::EventList<32> events = setup_events<kParts, kMatrix>();
	const Direct::State state = kMatrix ? matrix_state() : plain_state();
	if constexpr (kViaClap) {
		drop_direct();
		hosted_storage.reset();
		hosted_storage.emplace(
		    *plugin::clap::Hosted::adopt(plugin::clap::make_plugin<WarpInstrument>(&kBenchClapHost, &kDescriptor)));
		plugin::clap::ClapPlugin<WarpInstrument>::of(hosted_storage->plugin()).instrument().set_state(state);
		assert(ifp::matrix_takes<ifp::WarpRow>(state) && "the matrix takes the case's cables");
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
		assert(taken && "the matrix takes the case's cables");
		std::ignore = taken;
		std::ignore = inst.activate({.sample_rate = 44100.f, .max_block = static_cast<uint32_t>(n)}, bench_host);
		inst.start_processing();
		plugin::ProcessOut out{.left = std::span{out_left}.first(n), .right = std::span{out_right}.first(n)};
		std::ignore = inst.process({.frames = static_cast<uint32_t>(n), .events = events.events()}, out);
		for (std::size_t done = n; done < kSustainSamples; done += n) {
			std::ignore = inst.process({.frames = static_cast<uint32_t>(n)}, out);
		}
	}
}

template <std::size_t kParts, bool kViaClap, bool kMatrix>
void FloatInstrumentCase<kParts, kViaClap, kMatrix>::block(std::size_t n) {
	[[maybe_unused]] const auto flush = flush_.scope();
	if constexpr (kViaClap) {
		std::ignore = hosted_storage->process(static_cast<uint32_t>(n), {}, std::span{out_left}.first(n),
		                                      std::span{out_right}.first(n), nullptr);
	}
	else {
		plugin::ProcessOut out{.left = std::span{out_left}.first(n), .right = std::span{out_right}.first(n)};
		std::ignore = direct_instrument->process({.frames = static_cast<uint32_t>(n)}, out);
	}
}

template class FloatInstrumentCase<1, true>;
template class FloatInstrumentCase<4, true>;
template class FloatInstrumentCase<4, false>;
template class FloatInstrumentCase<4, false, true>;

} // namespace deluge::bench
