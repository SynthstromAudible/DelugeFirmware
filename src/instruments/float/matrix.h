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

#include "effects/kinds/kinds.h"
#include "effects/slot_state.h"
import deluge.instruments.modern.state;
#include "plugin/effect.h"
#include "plugin/instrument.h"
#include "plugin/types/mod_space.h"
#include "plugin/types/param.h"
#include "plugin/types/param_mapping.h"
#include "serialization/tree.h"
#include "serialization/value.h"
import deluge.instruments.modern.audio.matrix;

import std.compat;

import deluge.base.text.number_format;

/// @file
/// @brief A layer's own params (level, pan, the depth slots, macros and LFO rates), its mod matrix's destinations,
/// and its cables and LFOs as values in the state.
namespace deluge::instruments::fp {

namespace mf = instruments::modern::audio::matrix;

namespace detail {
inline constexpr std::array<std::string_view, 16> kDepthNames{
    "depth1", "depth2",  "depth3",  "depth4",  "depth5",  "depth6",  "depth7",  "depth8",
    "depth9", "depth10", "depth11", "depth12", "depth13", "depth14", "depth15", "depth16"};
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

/// @brief A layer's own params, by local id − kLevelParam: level, pan, depth slots 1–16, macros 1–4, LFO 1–4 rates,
/// and its parts' gain (which the default cable scales by velocity, the level multiplying it).
inline constexpr std::array<plugin::FloatParam, modern::state::kLayerParamCount> kLayerParams = [] {
	std::array<plugin::FloatParam, modern::state::kLayerParamCount> p{};
	p[0] = {.id = plugin::ParamId{modern::state::kLevelParam},
	        .name = "level",
	        .min = 0.f,
	        .max = 1.f,
	        .default_value = 1.f,
	        .space = plugin::ModSpace::Scale};
	p[1] = {.id = plugin::ParamId{modern::state::kPanParam},
	        .name = "pan",
	        .min = -1.f,
	        .max = 1.f,
	        .default_value = 0.f,
	        .flags = plugin::ParamFlag::Centred};
	for (uint32_t k = 0; k < 16; ++k) {
		p[2 + k] = {.id = plugin::ParamId{modern::state::kDepthParam + k},
		            .name = detail::kDepthNames[k],
		            .min = -1.f,
		            .max = 1.f,
		            .default_value = k == 0 || k == 15 ? 1.f : 0.f, // slots 1 and 16 carry a new layer's two cables
		            .flags = plugin::ParamFlag::Centred,
		            .scope = plugin::ModScope::Layer};
	}
	for (uint32_t k = 0; k < 4; ++k) {
		p[18 + k] = {.id = plugin::ParamId{modern::state::kMacroParam + k},
		             .name = detail::kMacroNames[k],
		             .min = 0.f,
		             .max = 1.f,
		             .default_value = 0.f,
		             .scope = plugin::ModScope::Layer};
		p[22 + k] = {.id = plugin::ParamId{modern::state::kLfoRateParam + k},
		             .name = detail::kLfoRateNames[k],
		             .min = 0.01f,
		             .max = 50.f,
		             .default_value = (k % 2 == 0) ? 1.f : 5.f,
		             .space = plugin::ModSpace::Log,
		             .scope = plugin::ModScope::Layer};
	}
	p[26] = {.id = plugin::ParamId{modern::state::kGainParam},
	         .name = "gain",
	         .min = 0.f,
	         .max = 1.f,
	         .default_value = 1.f,
	         .space = plugin::ModSpace::Scale};
	for (uint32_t k = 0; k < 20; ++k) {
		const detail::EnvStage& e = detail::kEnvStages[k % 5];
		p[27 + k] = {.id = plugin::ParamId{modern::state::kEnvParam + k},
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
	return local >= modern::state::kLevelParam && local < modern::state::kLevelParam + modern::state::kLayerParamCount;
}

/// @brief A layer's mod-matrix destinations for row @p R: the row's modulatable params (row_count of them), then
/// level, pan, the four LFO rates (each the scope of its LFO in @p lfos), the parts' gain, and the envelopes' params
/// (row_count + 7 + 5·envelope + stage, each the scope of its envelope in @p envelopes).
static_assert(modern::state::kMaxRowParams + 7 + 20 <= mf::kMaxDestinations, "a row's params and the layer's own fit");

template <class R>
struct LayerDestinations {
	std::array<mf::Destination, mf::kMaxDestinations> dests{};
	std::size_t count = 0;
	std::size_t row_count = 0;
	[[nodiscard]] std::span<const mf::Destination> view() const { return {dests.data(), count}; }

	LayerDestinations(const std::array<mf::LfoSettings, 4>& lfos, const std::array<mf::EnvSettings, 4>& envelopes) {
		const auto add = [&](const plugin::FloatParam& p, plugin::ModScope scope) {
			dests[count++] = {.id = static_cast<uint16_t>(p.id.value),
			                  .space = {.kind = p.space, .min = p.min, .max = p.max},
			                  .scope = scope};
		};
		for (const plugin::FloatParam& p : R::params()) {
			add(p, p.scope);
		}
		row_count = count; // NOLINT(cppcoreguidelines-prefer-member-initializer): the row's params counted
		add(kLayerParams[0], plugin::ModScope::Part);
		add(kLayerParams[1], plugin::ModScope::Part);
		for (std::size_t k = 0; k < 4; ++k) {
			add(kLayerParams[22 + k], lfos[k].scope);
		}
		add(kLayerParams[26], plugin::ModScope::Part);
		dests[count - 1].pool_gain = true;
		for (std::size_t k = 0; k < 20; ++k) {
			add(kLayerParams[27 + k], envelopes[k / 5].scope);
		}
	}
};

/// @brief Calls `f.template operator()<R>()` for the row of Rows that plays @p layer.
template <class... Rows, class Layer, class F>
void with_layer_row(const Layer& layer, const F& f) {
	std::size_t i = 0;
	std::ignore = ((i++ == layer.engine.index() ? (f.template operator()<Rows>(), true) : false) || ...);
}

/// @brief The scopes of @p layer's LFOs and envelopes.
template <class Layer>
[[nodiscard]] mf::ModulatorScopes scopes_of(const Layer& layer) {
	mf::ModulatorScopes out;
	for (std::size_t k = 0; k < 4; ++k) {
		out.lfos[k] = layer.lfos[k].scope;
		out.envs[k] = layer.envelopes[k].scope;
	}
	return out;
}

/// @return The local id of the param at @p index of slot @p slot's kind (dry/wet at index 31).
[[nodiscard]] constexpr uint32_t slot_param_id(uint32_t slot, uint32_t index) {
	return modern::state::kSlotParam + (slot * modern::state::kSlotParamStride) + index;
}
/// @brief Whether local id @p local is a slot param.
[[nodiscard]] constexpr bool slot_param(uint32_t local) {
	return local >= modern::state::kSlotParam;
}
/// @return The index in its slot of a kind's param @p param, the @p position-th of its kind's params: dry/wet at 31,
/// the rest by position (a param past 30 has none).
[[nodiscard]] constexpr std::optional<uint32_t> slot_index(const plugin::FloatParam& param, std::size_t position) {
	if (param.id == plugin::kDryWetParam) {
		return modern::state::kSlotParamStride - 1;
	}
	return position < modern::state::kSlotParamStride - 1 ? std::optional<uint32_t>{static_cast<uint32_t>(position)}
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
	[[nodiscard]] std::span<const SlotParams> view() const { return {slots.data(), count}; }

	explicit LayerSlots(const effects::ChainState& chain) {
		for (std::size_t k = 0; k < chain.count && k < effects::kMaxSlots; ++k) {
			slots[count++] = {.slot = chain.slots[k].id, .params = effects::kinds::kind_params(chain.slots[k].kind)};
		}
	}
};

/// @return Where slot param @p local lands in @p chain: the slot's position and the kind's param (its position in its
/// kind's params), or nullopt when no slot has that id or its kind has no param at that index.
struct SlotParamAt {
	std::size_t position = 0;
	std::size_t param = 0;
};
[[nodiscard]] inline std::optional<SlotParamAt> find_slot_param(const effects::ChainState& chain, uint32_t local) {
	if (local < modern::state::kSlotParam) {
		return std::nullopt;
	}
	const uint32_t id = (local - modern::state::kSlotParam) / modern::state::kSlotParamStride;
	const uint32_t index = (local - modern::state::kSlotParam) % modern::state::kSlotParamStride;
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

/// @brief The most slot params a layer's slot program reaches (and publishes): the slot chain's own cap, apart from
/// the row's (kMaxDestinations), so a wide row does not widen every slot table.
inline constexpr std::size_t kMaxSlotDestinations = 64;
static_assert(kMaxSlotDestinations <= mf::kMaxDestinations, "a slot program is a program");

/// @brief A layer's slot params as mod-matrix destinations, every one layer-scope: slot by slot, each kind's params
/// at their slot ids, at most kMaxSlotDestinations.
struct SlotDestinations {
	std::array<mf::Destination, kMaxSlotDestinations> dests{};
	std::size_t count = 0;
	[[nodiscard]] std::span<const mf::Destination> view() const { return {dests.data(), count}; }

	explicit SlotDestinations(std::span<const SlotParams> chain) {
		for (const SlotParams& slot : chain) {
			for (std::size_t i = 0; i < slot.params.size() && count < dests.size(); ++i) {
				const plugin::FloatParam& p = slot.params[i];
				if (const std::optional<uint32_t> index = slot_index(p, i)) {
					dests[count++] = {.id = static_cast<uint16_t>(slot_param_id(slot.slot, *index)),
					                  .space = {.kind = p.space, .min = p.min, .max = p.max},
					                  .scope = plugin::ModScope::Layer};
				}
			}
		}
	}
};

/// @brief @p layer's cables split by what they reach: a cable onto a slot param, and a depth cable onto such a
/// cable's slot, are the slot program's; the rest are the part program's.
template <class Layer>
struct SplitCables {
	std::array<mf::Cable, mf::kMaxCables> part{};
	std::size_t part_count = 0;
	std::array<mf::Cable, mf::kMaxCables> slot{};
	std::size_t slot_count = 0;

	explicit SplitCables(const Layer& layer) {
		std::array<bool, mf::kDepthSlots> slot_owned{};
		for (std::size_t c = 0; c < layer.cable_count; ++c) {
			const mf::Cable& cable = layer.cables[c];
			if (!cable.to_depth && slot_param(cable.target) && cable.slot < slot_owned.size()) {
				slot_owned[cable.slot] = true;
			}
		}
		for (std::size_t c = 0; c < layer.cable_count; ++c) {
			const mf::Cable& cable = layer.cables[c];
			const bool to_slot = cable.to_depth ? (cable.target < slot_owned.size() && slot_owned[cable.target])
			                                    : slot_param(cable.target);
			if (to_slot) {
				slot[slot_count++] = cable;
			}
			else {
				part[part_count++] = cable;
			}
		}
	}
};

/// @brief Compiles @p layer's cables for row @p R into @p out: every cable but those SplitCables gives the slot
/// program.
template <class R, class Layer>
[[nodiscard]] mf::CompileError compile_layer(const Layer& layer, mf::Program& out) {
	const LayerDestinations<R> d{layer.lfos, layer.envelopes};
	const SplitCables<Layer> split{layer};
	return mf::compile({split.part.data(), split.part_count}, d.view(), scopes_of(layer), out);
}

/// @brief Compiles the cables onto @p layer's slot params (and the depth cables onto theirs) over its slots @p chain
/// into @p out: a second program, evaluated in the layer pass.
template <class Layer>
// Out of line: its destinations stay off the frames of the codec and the state checks, which hold a program of their
// own.
[[nodiscard]] [[gnu::noinline]] mf::CompileError compile_slots(const Layer& layer, std::span<const SlotParams> chain,
                                                               mf::Program& out) {
	const SlotDestinations d{chain};
	const SplitCables<Layer> split{layer};
	// One depth slot, one cable, as within one program: the split must not let a part cable and a slot cable share one
	for (std::size_t s = 0; s < split.slot_count; ++s) {
		for (std::size_t p = 0; p < split.part_count; ++p) {
			if (split.slot[s].slot == split.part[p].slot) {
				out = {};
				return mf::CompileError::SlotTwice;
			}
		}
	}
	return mf::compile({split.slot.data(), split.slot_count}, d.view(), scopes_of(layer), out);
}

/// @brief Compiles the cables onto @p layer's own slots' params into @p out.
template <class Layer>
[[nodiscard]] mf::CompileError compile_slots(const Layer& layer, mf::Program& out) {
	const LayerSlots slots{layer.slots};
	return compile_slots(layer, slots.view(), out);
}

namespace detail {
/// The index of @p word in @p words, or nullopt.
template <std::size_t N>
[[nodiscard]] std::optional<std::size_t> index_of(const std::array<std::string_view, N>& words, std::string_view word) {
	for (std::size_t k = 0; k < N; ++k) {
		if (words[k] == word) {
			return k;
		}
	}
	return std::nullopt;
}
/// A slot param's name in a file: `slot<id>:<the kind's param name>`, or empty when @p chain has no such param.
[[nodiscard]] inline std::string slot_target_name(const effects::ChainState& chain, uint32_t local) {
	const std::optional<SlotParamAt> at = find_slot_param(chain, local);
	if (!at) {
		return {};
	}
	const effects::SlotState& slot = chain.slots[at->position];
	return "slot" + deluge::base::text::int_text(slot.id) + ":"
	       + std::string{effects::kinds::kind_params(slot.kind)[at->param].name};
}
/// The slot param @p name names (`slot<id>:<param>`) in @p chain: its local id; nullopt for a name of another form or
/// one naming no param of a slot there.
[[nodiscard]] inline std::optional<uint16_t> slot_target_named(const effects::ChainState& chain,
                                                               std::string_view name) {
	const std::size_t colon = name.find(':');
	if (!name.starts_with("slot") || colon == std::string_view::npos) {
		return std::nullopt;
	}
	uint32_t id = 0;
	for (const char c : name.substr(4, colon - 4)) {
		if (c < '0' || c > '9') {
			return std::nullopt;
		}
		id = (id * 10) + static_cast<uint32_t>(c - '0');
	}
	const std::string_view param = name.substr(colon + 1);
	for (std::size_t k = 0; k < chain.count && k < effects::kMaxSlots; ++k) {
		if (chain.slots[k].id != id) {
			continue;
		}
		const std::span<const plugin::FloatParam> params = effects::kinds::kind_params(chain.slots[k].kind);
		for (std::size_t i = 0; i < params.size(); ++i) {
			if (params[i].name == param) {
				if (const std::optional<uint32_t> index = slot_index(params[i], i)) {
					return static_cast<uint16_t>(slot_param_id(id, *index));
				}
			}
		}
	}
	return std::nullopt;
}
/// A cable's target's name for row @p R.
template <class R>
[[nodiscard]] std::string_view target_name(const mf::Cable& cable) {
	if (cable.to_depth) {
		return kDepthNames[cable.target];
	}
	for (const plugin::FloatParam& p : R::params()) {
		if (p.id.value == cable.target) {
			return p.name;
		}
	}
	for (const plugin::FloatParam& p : kLayerParams) {
		if (p.id.value == cable.target) {
			return p.name;
		}
	}
	return {};
}
/// The param named @p name for row @p R: its local id, or nullopt.
template <class R>
[[nodiscard]] std::optional<uint16_t> param_named(std::string_view name) {
	for (const plugin::FloatParam& p : R::params()) {
		if (p.name == name) {
			return static_cast<uint16_t>(p.id.value);
		}
	}
	for (const plugin::FloatParam& p : kLayerParams) {
		if (p.name == name) {
			return static_cast<uint16_t>(p.id.value);
		}
	}
	return std::nullopt;
}
inline constexpr std::array<std::string_view, 3> kPolarityNames{"asIs", "bipolar", "unipolar"};
inline constexpr std::array<std::string_view, 2> kScopeNames{"part", "layer"};
/// @p f in thousandths, as files hold whole numbers.
[[nodiscard]] inline serialization::Value thousandths(float f) {
	return serialization::Value::make_integer(static_cast<int64_t>(f * 1000.f + (f < 0.f ? -0.5f : 0.5f)));
}
} // namespace detail

/// @return @p layer's cables for row @p R: `[{"source", "target", "slot", "polarity", "invert", "curve"}]`, the slot
/// and a depth cable's target as their depth params' names, the curve in thousandths.
template <class R, class Layer>
[[nodiscard]] serialization::Value encode_cables(const Layer& layer) {
	auto out = serialization::Value::make_array();
	for (std::size_t c = 0; c < layer.cable_count; ++c) {
		const mf::Cable& cable = layer.cables[c];
		auto v = serialization::Value::make_map();
		v.set("source",
		      serialization::Value::make_text(std::string{mf::kSourceNames[std::to_underlying(cable.source)]}));
		v.set("target", serialization::Value::make_text(slot_param(cable.target) && !cable.to_depth
		                                                    ? detail::slot_target_name(layer.slots, cable.target)
															: std::string{detail::target_name<R>(cable)}));
		v.set("slot", serialization::Value::make_text(std::string{detail::kDepthNames[cable.slot]}));
		v.set("polarity",
		      serialization::Value::make_text(std::string{detail::kPolarityNames[std::to_underlying(cable.polarity)]}));
		v.set("invert", serialization::Value::make_integer(cable.invert ? 1 : 0));
		v.set("curve", detail::thousandths(cable.curve));
		out.append(std::move(v));
	}
	return out;
}

/// @brief Reads @p value, a layer's cables for row @p R, into @p layer (its slots read first). @return false (with
/// @p layer unchanged) on a name it does not know or a value out of range. A cable onto a param of a slot whose kind
/// this build does not know is dropped: its params are unknown.
template <class R, class Layer>
[[nodiscard]] bool decode_cables(const serialization::Value& value, Layer& layer) {
	if (!value.is_array() || value.items().size() > mf::kMaxCables) {
		return false;
	}
	std::array<mf::Cable, mf::kMaxCables> cables{};
	std::size_t count = 0;
	for (const serialization::Value& v : value.items()) {
		const std::string* source = serialization::text_of(v.find("source"));
		const std::string* target = serialization::text_of(v.find("target"));
		const std::string* slot = serialization::text_of(v.find("slot"));
		if (source == nullptr || target == nullptr || slot == nullptr) {
			return false;
		}
		const auto s = detail::index_of(mf::kSourceNames, *source);
		const auto own = detail::index_of(detail::kDepthNames, *slot);
		if (!s || !own) {
			return false;
		}
		mf::Cable cable{.source = static_cast<mf::Source>(*s), .slot = static_cast<uint8_t>(*own)};
		if (const auto depth = detail::index_of(detail::kDepthNames, *target)) {
			cable.to_depth = true;
			cable.target = static_cast<uint16_t>(*depth);
		}
		else if (const auto param = detail::param_named<R>(*target)) {
			cable.target = *param;
		}
		else if (const auto slot_target = detail::slot_target_named(layer.slots, *target)) {
			cable.target = *slot_target;
		}
		else if (target->starts_with("slot") && target->contains(':')) {
			continue; // a slot's param this build does not know
		}
		else {
			return false;
		}
		if (const std::string* polarity = serialization::text_of(v.find("polarity"))) {
			const auto pol = detail::index_of(detail::kPolarityNames, *polarity);
			if (!pol) {
				return false;
			}
			cable.polarity = static_cast<mf::Polarity>(*pol);
		}
		cable.invert = serialization::int_of(v.find("invert")).value_or(0) != 0;
		cable.curve =
		    static_cast<float>(std::clamp(serialization::int_of(v.find("curve")).value_or(0), -1000, 1000)) / 1000.f;
		cables[count++] = cable;
	}
	layer.cables = cables;
	layer.cable_count = static_cast<uint8_t>(count);
	return true;
}

/// @return @p layer's LFOs: `[{"scope", "trigger", "sync", "feel", "shape", "phase"}]`, the phase in thousandths.
template <class Layer>
[[nodiscard]] serialization::Value encode_lfos(const Layer& layer) {
	auto out = serialization::Value::make_array();
	for (const mf::LfoSettings& lfo : layer.lfos) {
		auto v = serialization::Value::make_map();
		const auto word = [](std::string_view w) { return serialization::Value::make_text(std::string{w}); };
		v.set("scope", word(detail::kScopeNames[std::to_underlying(lfo.scope)]));
		v.set("trigger", word(mf::kLfoTriggerNames[std::to_underlying(lfo.trigger)]));
		v.set("sync", word(mf::kLfoSyncNames[std::to_underlying(lfo.sync)]));
		v.set("feel", word(mf::kLfoFeelNames[std::to_underlying(lfo.feel)]));
		v.set("shape", word(mf::kLfoShapeNames[std::to_underlying(lfo.shape)]));
		v.set("phase", detail::thousandths(lfo.phase));
		out.append(std::move(v));
	}
	return out;
}

/// @brief Reads @p value, a layer's LFOs, into @p layer, keeping what it lacks. @return false (with @p layer
/// unchanged) on a word it does not know.
template <class Layer>
[[nodiscard]] bool decode_lfos(const serialization::Value& value, Layer& layer) {
	if (!value.is_array()) {
		return false;
	}
	auto lfos = layer.lfos;
	const std::size_t n = std::min<std::size_t>(value.items().size(), lfos.size());
	for (std::size_t k = 0; k < n; ++k) {
		const serialization::Value& v = value.items()[k];
		mf::LfoSettings& lfo = lfos[k];
		bool ok = true;
		const auto read = [&]<class E, std::size_t N>(const char* key, const std::array<std::string_view, N>& words,
		                                              E& out) {
			if (const std::string* w = serialization::text_of(v.find(key))) {
				const auto i = detail::index_of(words, *w);
				ok = ok && i.has_value();
				if (i) {
					out = static_cast<E>(*i);
				}
			}
		};
		read("scope", detail::kScopeNames, lfo.scope);
		read("trigger", mf::kLfoTriggerNames, lfo.trigger);
		read("sync", mf::kLfoSyncNames, lfo.sync);
		read("feel", mf::kLfoFeelNames, lfo.feel);
		read("shape", mf::kLfoShapeNames, lfo.shape);
		if (const auto phase = serialization::int_of(v.find("phase"))) {
			lfo.phase = static_cast<float>(std::clamp(*phase, 0, 999)) / 1000.f;
		}
		if (!ok) {
			return false;
		}
	}
	layer.lfos = lfos;
	return true;
}

/// @return @p layer's envelopes: `[{"kind", "scope", "attackCurve", "decayCurve", "releaseCurve", "retrigger",
/// "legato"}]`, the curves in thousandths of an octave.
template <class Layer>
[[nodiscard]] serialization::Value encode_envelopes(const Layer& layer) {
	auto out = serialization::Value::make_array();
	for (const mf::EnvSettings& env : layer.envelopes) {
		auto v = serialization::Value::make_map();
		const auto word = [](std::string_view w) { return serialization::Value::make_text(std::string{w}); };
		v.set("kind", word(mf::kEnvKindNames[std::to_underlying(env.kind)]));
		v.set("scope", word(detail::kScopeNames[std::to_underlying(env.scope)]));
		v.set("attackCurve", detail::thousandths(env.attack_curve));
		v.set("decayCurve", detail::thousandths(env.decay_curve));
		v.set("releaseCurve", detail::thousandths(env.release_curve));
		v.set("retrigger", word(mf::kEnvRetriggerNames[std::to_underlying(env.retrigger)]));
		v.set("legato", serialization::Value::make_integer(env.legato ? 1 : 0));
		out.append(std::move(v));
	}
	return out;
}

/// @brief Reads @p value, a layer's envelopes, into @p layer, keeping what it lacks. @return false (with @p layer
/// unchanged) on a word it does not know.
template <class Layer>
[[nodiscard]] bool decode_envelopes(const serialization::Value& value, Layer& layer) {
	if (!value.is_array()) {
		return false;
	}
	auto envelopes = layer.envelopes;
	const std::size_t n = std::min<std::size_t>(value.items().size(), envelopes.size());
	for (std::size_t k = 0; k < n; ++k) {
		const serialization::Value& v = value.items()[k];
		mf::EnvSettings& env = envelopes[k];
		bool ok = true;
		const auto read = [&]<class E, std::size_t N>(const char* key, const std::array<std::string_view, N>& words,
		                                              E& out) {
			if (const std::string* w = serialization::text_of(v.find(key))) {
				const auto i = detail::index_of(words, *w);
				ok = ok && i.has_value();
				if (i) {
					out = static_cast<E>(*i);
				}
			}
		};
		const auto curve = [&](const char* key, float& out) {
			if (const auto c = serialization::int_of(v.find(key))) {
				out = static_cast<float>(std::clamp(*c, -24000, 24000)) / 1000.f;
			}
		};
		read("kind", mf::kEnvKindNames, env.kind);
		read("scope", detail::kScopeNames, env.scope);
		read("retrigger", mf::kEnvRetriggerNames, env.retrigger);
		curve("attackCurve", env.attack_curve);
		curve("decayCurve", env.decay_curve);
		curve("releaseCurve", env.release_curve);
		if (const auto legato = serialization::int_of(v.find("legato"))) {
			env.legato = *legato != 0;
		}
		if (!ok) {
			return false;
		}
	}
	layer.envelopes = envelopes;
	return true;
}

/// @brief Whether @p layer's cables compile for row @p R, its slot program's included. Out of line: the program it
/// compiles into is kilobytes, kept off its callers' frames (the codec's, the state checks').
template <class R, class Layer>
[[nodiscard]] [[gnu::noinline]] bool layer_compiles(const Layer& layer) {
	// A setting picks code and is never cabled
	for (std::size_t c = 0; c < layer.cable_count; ++c) {
		const mf::Cable& cable = layer.cables[c];
		for (const plugin::FloatParam& p : R::params()) {
			if (!cable.to_depth && p.id.value == cable.target && p.flags.has(plugin::ParamFlag::Setting)) {
				return false;
			}
		}
	}
	mf::Program program;
	return compile_layer<R>(layer, program) == mf::CompileError::None
	       && compile_slots(layer, program) == mf::CompileError::None;
}

/// @brief Whether every layer of @p state has cables the matrix takes, its slot program's included.
template <class... Rows, class State>
[[nodiscard]] bool matrix_takes(const State& state) {
	bool ok = true;
	for (std::size_t l = 0; l < state.layer_count && l < state.layers.size(); ++l) {
		with_layer_row<Rows...>(state.layers[l], [&]<class R> { ok = ok && layer_compiles<R>(state.layers[l]); });
	}
	return ok;
}

} // namespace deluge::instruments::fp
