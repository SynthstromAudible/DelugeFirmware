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
#include "plugin/instrument.h"
#include "plugin/plugin.h"
#include "plugin/types/param.h"

#include <concepts>
#include <cstdint>
#include <span>

/// @file
/// @brief The effect concept, the instrument concept's sibling: CLAP's plugin without notes, a stereo block processed
/// in place. plugin/clap/make_plugin.h turns any such effect into a clap_plugin_t with an audio input and output.
namespace deluge::plugin {

/// @brief One block for an effect: the stereo block processed in place.
struct EffectBlock {
	uint32_t frames = 0;           ///< At most Activate::max_block.
	std::span<const Event> events; ///< Param events, offset order, every offset below frames.
	Transport transport{};         ///< The host's at the block's first sample.
	std::span<float> left;         ///< frames long, read and written.
	std::span<float> right;        ///< frames long, read and written.
};

/// @brief Every effect's dry/wet param id: 0 dry, 1 wet, equal-power.
inline constexpr ParamId kDryWetParam{0xFFFF};

/// @brief An effect over host H: activation, state, params and the block, as CLAP's plugin has them.
/// @details activate, deactivate and set_state run on the interaction tier and may allocate through the host (delay
/// lines Large, hot state Fast), returning false, nothing changed, when memory runs out; start_processing,
/// stop_processing and process run on the audio tier and never allocate. process returns Continue, Tail (its input is
/// silent and it still rings) or Sleep (silent). A param changed between blocks glides across the next block, never
/// stepping at its edge. A kind's params are fixed, so params() is static. The concept requires no note port: a kind
/// may declare one later through CLAP's note-ports extension.
template <class E, class H>
concept effect = instrument_plugin<E> && instrument_host<H>
                 && requires(E& fx, const E& c, const E::State& state, const Activate& activate, H& host,
                             EffectBlock& block, ParamId id) {
	                    { E::params() } -> std::same_as<std::span<const FloatParam>>;
	                    { c.value(id) } -> std::same_as<float>;
	                    { c.state() } -> std::same_as<const typename E::State&>;
	                    { fx.activate(activate, host) } -> std::same_as<bool>;
	                    fx.deactivate();
	                    { fx.set_state(state) } -> std::same_as<bool>;
	                    fx.start_processing();
	                    fx.stop_processing();
	                    { fx.process(block) } -> std::same_as<Status>;
	                    { c.cost_per_sample() } -> std::same_as<uint32_t>;
                    };

} // namespace deluge::plugin
