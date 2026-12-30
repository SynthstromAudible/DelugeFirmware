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
#include "plugin/types/param.h"
#include "plugin/types/param_mapping.h"
#include "serialization/tree.h"

/// @file
/// @brief A layer's cables, LFOs and envelopes as values in the state, by the names files hold, and whether its
/// cables compile.
export module deluge.instruments.modern.codec:matrix;

import std.compat;
import deluge.base.text.number_format;
import deluge.instruments.modern.state;
import deluge.instruments.modern.audio.matrix;
import deluge.instruments.modern.audio.layers;
import deluge.serialization.value;

namespace deluge::instruments::modern::codec {

namespace matrix = instruments::modern::audio::matrix;
namespace state = instruments::modern::state;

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
	const std::optional<audio::layers::SlotParamAt> at = audio::layers::find_slot_param(chain, local);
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
				if (const std::optional<uint32_t> index = audio::layers::slot_index(params[i], i)) {
					return static_cast<uint16_t>(audio::layers::slot_param_id(id, *index));
				}
			}
		}
	}
	return std::nullopt;
}
/// A cable's target's name for row @p R.
template <class R>
[[nodiscard]] std::string_view target_name(const matrix::Cable& cable) {
	if (cable.to_depth) {
		return audio::layers::kDepthNames[cable.target];
	}
	for (const plugin::FloatParam& p : R::params()) {
		if (p.id.value == cable.target) {
			return p.name;
		}
	}
	for (const plugin::FloatParam& p : audio::layers::kLayerParams) {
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
	for (const plugin::FloatParam& p : audio::layers::kLayerParams) {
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

} // namespace deluge::instruments::modern::codec

export namespace deluge::instruments::modern::codec {

/// @brief Calls `f.template operator()<R>()` for the row of Rows that plays @p layer.
template <class... Rows, class Layer, class F>
void with_layer_row(const Layer& layer, const F& f) {
	std::size_t i = 0;
	std::ignore = ((i++ == layer.engine.index() ? (f.template operator()<Rows>(), true) : false) || ...);
}

/// @return @p layer's cables for row @p R: `[{"source", "target", "slot", "polarity", "invert", "curve"}]`, the slot
/// and a depth cable's target as their depth params' names, the curve in thousandths.
template <class R, class Layer>
[[nodiscard]] serialization::Value encode_cables(const Layer& layer) {
	auto out = serialization::Value::make_array();
	for (std::size_t c = 0; c < layer.cable_count; ++c) {
		const matrix::Cable& cable = layer.cables[c];
		auto v = serialization::Value::make_map();
		v.set("source",
		      serialization::Value::make_text(std::string{matrix::kSourceNames[std::to_underlying(cable.source)]}));
		v.set("target", serialization::Value::make_text(audio::layers::slot_param(cable.target) && !cable.to_depth
		                                                    ? detail::slot_target_name(layer.slots, cable.target)
															: std::string{detail::target_name<R>(cable)}));
		v.set("slot", serialization::Value::make_text(std::string{audio::layers::kDepthNames[cable.slot]}));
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
	if (!value.is_array() || value.items().size() > matrix::kMaxCables) {
		return false;
	}
	std::array<matrix::Cable, matrix::kMaxCables> cables{};
	std::size_t count = 0;
	for (const serialization::Value& v : value.items()) {
		const std::string* source = serialization::text_of(v.find("source"));
		const std::string* target = serialization::text_of(v.find("target"));
		const std::string* slot = serialization::text_of(v.find("slot"));
		if (source == nullptr || target == nullptr || slot == nullptr) {
			return false;
		}
		const auto s = detail::index_of(matrix::kSourceNames, *source);
		const auto own = detail::index_of(audio::layers::kDepthNames, *slot);
		if (!s || !own) {
			return false;
		}
		matrix::Cable cable{.source = static_cast<matrix::Source>(*s), .slot = static_cast<uint8_t>(*own)};
		if (const auto depth = detail::index_of(audio::layers::kDepthNames, *target)) {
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
			cable.polarity = static_cast<matrix::Polarity>(*pol);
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
	for (const matrix::LfoSettings& lfo : layer.lfos) {
		auto v = serialization::Value::make_map();
		const auto word = [](std::string_view w) { return serialization::Value::make_text(std::string{w}); };
		v.set("scope", word(detail::kScopeNames[std::to_underlying(lfo.scope)]));
		v.set("trigger", word(matrix::kLfoTriggerNames[std::to_underlying(lfo.trigger)]));
		v.set("sync", word(matrix::kLfoSyncNames[std::to_underlying(lfo.sync)]));
		v.set("feel", word(matrix::kLfoFeelNames[std::to_underlying(lfo.feel)]));
		v.set("shape", word(matrix::kLfoShapeNames[std::to_underlying(lfo.shape)]));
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
		matrix::LfoSettings& lfo = lfos[k];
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
		read("trigger", matrix::kLfoTriggerNames, lfo.trigger);
		read("sync", matrix::kLfoSyncNames, lfo.sync);
		read("feel", matrix::kLfoFeelNames, lfo.feel);
		read("shape", matrix::kLfoShapeNames, lfo.shape);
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
	for (const matrix::EnvSettings& env : layer.envelopes) {
		auto v = serialization::Value::make_map();
		const auto word = [](std::string_view w) { return serialization::Value::make_text(std::string{w}); };
		v.set("kind", word(matrix::kEnvKindNames[std::to_underlying(env.kind)]));
		v.set("scope", word(detail::kScopeNames[std::to_underlying(env.scope)]));
		v.set("attackCurve", detail::thousandths(env.attack_curve));
		v.set("decayCurve", detail::thousandths(env.decay_curve));
		v.set("releaseCurve", detail::thousandths(env.release_curve));
		v.set("retrigger", word(matrix::kEnvRetriggerNames[std::to_underlying(env.retrigger)]));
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
		matrix::EnvSettings& env = envelopes[k];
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
		read("kind", matrix::kEnvKindNames, env.kind);
		read("scope", detail::kScopeNames, env.scope);
		read("retrigger", matrix::kEnvRetriggerNames, env.retrigger);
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
		const matrix::Cable& cable = layer.cables[c];
		for (const plugin::FloatParam& p : R::params()) {
			if (!cable.to_depth && p.id.value == cable.target && p.flags.has(plugin::ParamFlag::Setting)) {
				return false;
			}
		}
	}
	matrix::Program program;
	return audio::layers::compile_layer<R>(layer, program) == matrix::CompileError::None
	       && audio::layers::compile_slots(layer, program) == matrix::CompileError::None;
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

} // namespace deluge::instruments::modern::codec
