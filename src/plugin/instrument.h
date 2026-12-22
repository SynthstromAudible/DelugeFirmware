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

#include "plugin/events.h"
#include "plugin/plugin.h"
#include "plugin/types/cull_kind.h"
#include "plugin/types/engine_view.h"
#include "plugin/types/mod_space.h"
#include "plugin/types/param.h"
#include "plugin/types/param_mapping.h"

import std.compat;

/// @file
/// @brief The instrument concept: CLAP's lifecycle, events and ports in C++, statically dispatched inside an
/// instrument. plugin/clap/make_plugin.h turns any such instrument into a clap_plugin_t, the boundary the host calls.
namespace deluge::plugin {

/// @brief One published param; values are in [min, max] in the param's own units.
struct FloatParam {
	ParamId id;                ///< Stable across versions (CLAP's clap_id).
	std::string_view name;     ///< Shown to users and written to files.
	float min = 0.f;           ///< The lowest value.
	float max = 1.f;           ///< The highest value.
	float default_value = 0.f; ///< A new instance's value.
	// The initializer lets a row leave the flags out
	ParamFlags flags{};                // NOLINT(readability-redundant-member-init)
	ModSpace space = ModSpace::Linear; ///< Where modulation adds.
	ModScope scope = ModScope::Part;   ///< Per part or per layer.
	/// An ENUM param's step names, step k at the value min + k (shown and typed by them); empty: a number.
	std::span<const std::string_view> choices{}; // NOLINT(readability-redundant-member-init): a row leaves it out
};

/// @brief What activation fixes until deactivation.
struct Activate {
	float sample_rate = 44100.f; ///< Hz.
	uint32_t max_block = 128;    ///< The longest block process() is given, in samples.
};

/// @brief One block in.
struct ProcessIn {
	uint32_t frames = 0;                    ///< Samples, at most Activate::max_block.
	std::span<const Event> events;          ///< In offset order, every offset below frames.
	std::span<const float> sidechain_left;  ///< Empty when the host feeds none.
	std::span<const float> sidechain_right; ///< Empty when the host feeds none.
	Transport transport{};                  ///< The host's transport at the block's first sample.
};

/// @brief One block out. left/right are written, not added to; aux is empty when the host takes no send.
struct ProcessOut {
	std::span<float> left;             ///< The main output's left channel, frames long.
	std::span<float> right;            ///< The main output's right channel, frames long.
	std::span<float> aux_left;         ///< The send's left channel, or empty.
	std::span<float> aux_right;        ///< The send's right channel, or empty.
	NoteEnds<64>* note_ends = nullptr; ///< Where NoteEnds go; null when the host takes none.
	EngineView* engine_view = nullptr; ///< Where the watched sound's engine view goes; null when nothing is watched.
	uint8_t engine_view_layer = 0;     ///< Which layer of the sound to report into `engine_view`.
};

/// @brief What the instrument needs next (CLAP's process status).
enum class Status : uint8_t {
	Continue, ///< Sounding: call again next block.
	Tail,     ///< Only tails sound: call again until Sleep.
	Sleep,    ///< Silent until the next event: the host may skip it.
};

/// @brief What a resource is, and so what a view of it points at.
enum class ResourceKind : uint8_t {
	FloatWavetable,   ///< A flat-read table (Kind::PLAIN); a view is a `const dsp::fp::wavetable::View*`.
	FloatWavetable2D, ///< A rotating table (Kind::ROTATING); a view is a `const dsp::fp::wavetable::View*`.
};
/// @brief A lease on one resource.
using ResourceHandle = uint32_t;
inline constexpr ResourceHandle kNoResource = 0; ///< No lease: its view is null.

/// @brief Where memory should live.
enum class Placement : uint8_t {
	Fast,   ///< On-chip SRAM, else SDRAM.
	Large,  ///< SDRAM.
	Render, ///< On-chip SRAM only, null when there is none: the render's working set (memory class R). The caller
	        ///< decides what a refusal means (a float pool spills its lines to Large and counts it).
};

/// @brief What a host gives an instrument: the budget, the voice clock, memory and resources. allocate, free,
/// request and release are called on the interaction tier only; view on either tier.
template <class H>
concept instrument_host = requires(H& host, const H& c, uint32_t cycles, std::size_t bytes, Placement where, void* p,
                                   ResourceKind kind, std::string_view path, ResourceHandle handle) {
	host.admit(cycles);
	{ c.direness() } -> std::same_as<int32_t>;
	{ c.clock() } -> std::same_as<uint32_t>;
	{ host.allocate(bytes, bytes, where) } -> std::same_as<void*>;
	host.free(p);
	host.request_main(); ///< any tier: asks for the instrument's on_main_thread() soon
	{ host.request(kind, path) } -> std::same_as<ResourceHandle>;
	host.release(handle);
	{ c.view(handle) } -> std::same_as<const void*>;
};

/// @brief An instrument the host can budget and cull.
/// @details marginal_cost: cycles per block one more note adds. cull_rating: its best victim on the legacy voice's
/// scale (higher goes first: bits 30–31 priority, 27–29 voice count, 24–26 envelope stage, 0–23 time in stage),
/// skipping voices already leaving when asked; none when it has no voice. cull: that victim's one-block fade.
template <class I>
concept budgeted = requires(I& inst, const I& rated, CullKind kind, bool skip) {
	{ rated.marginal_cost() } -> std::same_as<uint32_t>;
	{ rated.cull_rating(skip) } -> std::same_as<std::optional<uint32_t>>;
	inst.cull(kind);
	{ rated.voice_count() } -> std::same_as<uint32_t>;
};

/// @brief An instrument over host H: activation, state, params and the block, as CLAP's plugin has them.
/// @details activate, deactivate and set_state run on the interaction tier (CLAP's main thread) and may allocate
/// through the host; start_processing, stop_processing and process run on the audio tier and never allocate.
/// set_state returns false, the state unchanged, when it cannot get the memory the state needs; state() is the state
/// last set. on_main_thread() is the interaction tier's call the instrument asked for through its host's
/// request_main(). A process of 0 frames applies its param events and renders nothing (CLAP's params flush); it is
/// valid on either tier, active or not, while no block is processing. params() is the instance's: a state may change
/// the list (set_state on the interaction tier), and its host then reads it again.
template <class I, class H>
concept instrument = instrument_plugin<I> && instrument_host<H> && budgeted<I>
                     && requires(I& inst, const I& c, const I::State& state, const Activate& activate, H& host,
                                 const ProcessIn& in, ProcessOut& out, ParamId id) {
	                        { c.params() } -> std::same_as<std::span<const FloatParam>>;
	                        { c.value(id) } -> std::same_as<float>;
	                        { c.state() } -> std::same_as<const typename I::State&>;
	                        { inst.activate(activate, host) } -> std::same_as<bool>;
	                        inst.deactivate();
	                        { inst.set_state(state) } -> std::same_as<bool>;
	                        inst.start_processing();
	                        inst.on_main_thread();
	                        inst.stop_processing();
	                        { inst.process(in, out) } -> std::same_as<Status>;
                        };

} // namespace deluge::plugin
