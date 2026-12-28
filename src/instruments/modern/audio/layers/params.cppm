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
#include "effects/slot_state.h"
#include "plugin/types/float_param.h"
#include "plugin/types/mod_space.h"
#include "plugin/types/param.h"
#include "plugin/types/param_mapping.h"

/// @file
/// @brief A layer's own params (level, pan, the depth slots, macros, LFO rates, the parts' gain and the envelopes')
/// and its post-sum slots' param ids.
export module deluge.instruments.modern.audio.layers:params;

import std.compat;
import deluge.instruments.modern.state;
import deluge.instruments.modern.audio.matrix;

namespace deluge::instruments::modern::audio::layers {

namespace matrix = instruments::modern::audio::matrix;
namespace state = instruments::modern::state;

namespace detail {
inline constexpr std::array<std::string_view, 4> kMacroNames{"macro1", "macro2", "macro3", "macro4"};
inline constexpr std::array<std::string_view, 4> kLfoRateNames{"lfo1Rate", "lfo2Rate", "lfo3Rate", "lfo4Rate"};
inline constexpr std::array<std::string_view, 20> kEnvNames{
    "env1Attack",  "env1Hold",    "env1Decay",   "env1Sustain", "env1Release", "env2Attack", "env2Hold",
    "env2Decay",   "env2Sustain", "env2Release", "env3Attack",  "env3Hold",    "env3Decay",  "env3Sustain",
    "env3Release", "env4Attack",  "env4Hold",    "env4Decay",   "env4Sustain", "env4Release"};
/// Each envelope stage's param: its range, default and space (attack, hold, decay, sustain, release).
struct EnvStage {
	float min, max, default_value;
	plugin::ModSpace space;
};
inline constexpr std::array<EnvStage, 5> kEnvStages{{
    {.min = 0.0005f, .max = 10.f, .default_value = 0.002f, .space = plugin::ModSpace::Log},
    {.min = 0.f, .max = 10.f, .default_value = 0.f, .space = plugin::ModSpace::Linear},
    {.min = 0.0005f, .max = 10.f, .default_value = 0.3f, .space = plugin::ModSpace::Log},
    {.min = 0.f, .max = 1.f, .default_value = 1.f, .space = plugin::ModSpace::Level},
    {.min = 0.0005f, .max = 10.f, .default_value = 0.1f, .space = plugin::ModSpace::Log},
}};
} // namespace detail

} // namespace deluge::instruments::modern::audio::layers

export namespace deluge::instruments::modern::audio::layers {

/// @brief The depth slots' param names, depth1 to depth16 (a cable onto a depth slot names it by these).
inline constexpr std::array<std::string_view, 16> kDepthNames{
    "depth1", "depth2",  "depth3",  "depth4",  "depth5",  "depth6",  "depth7",  "depth8",
    "depth9", "depth10", "depth11", "depth12", "depth13", "depth14", "depth15", "depth16"};

/// @brief A layer's own params, by local id − kLevelParam: level, pan, depth slots 1–16, macros 1–4, LFO 1–4 rates,
/// and its parts' gain (which the default cable scales by velocity, the level multiplying it).
inline constexpr std::array<plugin::FloatParam, state::kLayerParamCount> kLayerParams = [] {
	std::array<plugin::FloatParam, state::kLayerParamCount> p{};
	p[0] = {.id = plugin::ParamId{state::kLevelParam},
	        .name = "level",
	        .min = 0.f,
	        .max = 1.f,
	        .default_value = 1.f,
	        .space = plugin::ModSpace::Scale};
	p[1] = {.id = plugin::ParamId{state::kPanParam},
	        .name = "pan",
	        .min = -1.f,
	        .max = 1.f,
	        .default_value = 0.f,
	        .flags = plugin::ParamFlag::Centred};
	for (uint32_t k = 0; k < 16; ++k) {
		p[2 + k] = {.id = plugin::ParamId{state::kDepthParam + k},
		            .name = kDepthNames[k],
		            .min = -1.f,
		            .max = 1.f,
		            .default_value = k == 0 || k == 15 ? 1.f : 0.f, // slots 1 and 16 carry a new layer's two cables
		            .flags = plugin::ParamFlag::Centred,
		            .scope = plugin::ModScope::Layer};
	}
	for (uint32_t k = 0; k < 4; ++k) {
		p[18 + k] = {.id = plugin::ParamId{state::kMacroParam + k},
		             .name = detail::kMacroNames[k],
		             .min = 0.f,
		             .max = 1.f,
		             .default_value = 0.f,
		             .scope = plugin::ModScope::Layer};
		p[22 + k] = {.id = plugin::ParamId{state::kLfoRateParam + k},
		             .name = detail::kLfoRateNames[k],
		             .min = 0.01f,
		             .max = 50.f,
		             .default_value = (k % 2 == 0) ? 1.f : 5.f,
		             .space = plugin::ModSpace::Log,
		             .scope = plugin::ModScope::Layer};
	}
	p[26] = {.id = plugin::ParamId{state::kGainParam},
	         .name = "gain",
	         .min = 0.f,
	         .max = 1.f,
	         .default_value = 1.f,
	         .space = plugin::ModSpace::Scale};
	for (uint32_t k = 0; k < 20; ++k) {
		const detail::EnvStage& e = detail::kEnvStages[k % 5];
		p[27 + k] = {.id = plugin::ParamId{state::kEnvParam + k},
		             .name = detail::kEnvNames[k],
		             .min = e.min,
		             .max = e.max,
		             .default_value = e.default_value,
		             .space = e.space};
	}
	return p;
}();

/// @brief Whether local id @p local is one of a layer's own params.
[[nodiscard]] constexpr bool layer_param(uint32_t local) {
	return local >= state::kLevelParam && local < state::kLevelParam + state::kLayerParamCount;
}

/// @return The local id of the param at @p index of slot @p slot's kind (dry/wet at index 31).
[[nodiscard]] constexpr uint32_t slot_param_id(uint32_t slot, uint32_t index) {
	return state::kSlotParam + (slot * state::kSlotParamStride) + index;
}
/// @brief Whether local id @p local is a slot param.
[[nodiscard]] constexpr bool slot_param(uint32_t local) {
	return local >= state::kSlotParam;
}
/// @return The index in its slot of a kind's param @p param, the @p position-th of its kind's params: dry/wet at 31,
/// the rest by position (a param past 30 has none).
[[nodiscard]] constexpr std::optional<uint32_t> slot_index(const plugin::FloatParam& param, std::size_t position) {
	if (param.id == plugin::kDryWetParam) {
		return state::kSlotParamStride - 1;
	}
	return position < state::kSlotParamStride - 1 ? std::optional<uint32_t>{static_cast<uint32_t>(position)}
	                                              : std::nullopt;
}

/// @brief One post-sum slot of a layer, as its params are published: its id and its kind's params.
struct SlotParams {
	uint8_t slot = 0;
	std::span<const plugin::FloatParam> params;
};

/// @brief A layer's slots, each with its kind's params (none for a kind the list does not know).
struct LayerSlots {
	std::array<SlotParams, effects::kMaxSlots> slots{};
	std::size_t count = 0;
	[[nodiscard]] constexpr std::span<const SlotParams> view() const { return {slots.data(), count}; }

	constexpr explicit LayerSlots(const effects::ChainState& chain) {
		for (std::size_t k = 0; k < chain.count && k < effects::kMaxSlots; ++k) {
			slots[count++] = {.slot = chain.slots[k].id, .params = effects::kinds::kind_params(chain.slots[k].kind)};
		}
	}
};

/// @brief Where a slot param lands in a chain: the slot's position and the kind's param (its position in its kind's
/// params).
struct SlotParamAt {
	std::size_t position = 0;
	std::size_t param = 0;
};
/// @return Where slot param @p local lands in @p chain, or nullopt when no slot has that id or its kind has no param at
/// that index.
[[nodiscard]] inline std::optional<SlotParamAt> find_slot_param(const effects::ChainState& chain, uint32_t local) {
	if (local < state::kSlotParam) {
		return std::nullopt;
	}
	const uint32_t id = (local - state::kSlotParam) / state::kSlotParamStride;
	const uint32_t index = (local - state::kSlotParam) % state::kSlotParamStride;
	for (std::size_t k = 0; k < chain.count && k < effects::kMaxSlots; ++k) {
		if (chain.slots[k].id != id) {
			continue;
		}
		const std::span<const plugin::FloatParam> params = effects::kinds::kind_params(chain.slots[k].kind);
		for (std::size_t i = 0; i < params.size(); ++i) {
			if (slot_index(params[i], i) == index) {
				return SlotParamAt{.position = k, .param = i};
			}
		}
		return std::nullopt;
	}
	return std::nullopt;
}

} // namespace deluge::instruments::modern::audio::layers
