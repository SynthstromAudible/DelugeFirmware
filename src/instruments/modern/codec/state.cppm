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

#include "effects/slot_state.h"
#include "instruments/float/matrix.h"
#include "plugin/plugin.h"
#include "plugin/types/voice_priority.h"
#include "serialization/tree.h"
#include "serialization/value.h"

/// @file
/// @brief The modern instrument's state as a value: `{"layers": [{"engine": <row name>, <row name>: <its sound>,
/// "keys": [lo, hi], "velocities": [lo, hi], "polyphony": n, "wavetables": [path, path, ...] (at least two, up to the
/// last in use), "cables": [...], "lfos": [...], "slots": [{"id": n, "kind": <CLAP id>, "state": <the effect's>}],
/// "nextSlotId": n}], "priority": n}` (cables and LFOs as matrix.h writes them; a slot cable's target
/// `slot<id>:<param>`).
export module deluge.instruments.modern.codec:state;

import std.compat;
import deluge.instruments.modern.state;
import :rows;

export namespace deluge::instruments::modern::codec {} // namespace deluge::instruments::modern::codec

namespace deluge::instruments::modern::codec::detail {
[[nodiscard]] inline serialization::Value pair_of(int64_t a, int64_t b) {
	auto v = serialization::Value::make_array();
	v.append(serialization::Value::make_integer(a));
	v.append(serialization::Value::make_integer(b));
	return v;
}
/// A velocity in thousandths: files hold whole numbers.
[[nodiscard]] inline int64_t milli(float v) {
	return std::lround(v * 1000.f);
}
[[nodiscard]] inline std::optional<std::array<int32_t, 2>> read_pair(const serialization::Value* node) {
	if (node == nullptr || !node->is_array() || node->items().size() != 2) {
		return std::nullopt;
	}
	const serialization::Value* items = node->items().data();
	const auto a = serialization::int_of(items);
	const auto b = serialization::int_of(items + 1);
	if (!a || !b) {
		return std::nullopt;
	}
	return std::array<int32_t, 2>{*a, *b};
}
/// @return @p chain's slots as a value.
[[nodiscard]] inline serialization::Value encode_slots(const effects::ChainState& chain) {
	auto out = serialization::Value::make_array();
	for (std::size_t k = 0; k < chain.count && k < effects::kMaxSlots; ++k) {
		const effects::SlotState& s = chain.slots[k];
		auto v = serialization::Value::make_map();
		v.set("id", serialization::Value::make_integer(s.id));
		v.set("kind", serialization::Value::make_text(s.kind));
		v.set("state", s.state);
		out.append(std::move(v));
	}
	return out;
}
/// @brief Reads @p value, a layer's slots, into @p chain: each slot's id, kind and state as written (a kind this build
/// does not know is kept as it is). @return false on a slot without an id in range or a kind.
[[nodiscard]] inline bool decode_slots(const serialization::Value& value, effects::ChainState& chain) {
	if (!value.is_array()) {
		return false;
	}
	effects::ChainState read;
	// The next id as an order: 1 to 255, then 256 for spent (next_id 0)
	uint32_t next = 1;
	for (const serialization::Value& v : value.items()) {
		const auto id = serialization::int_of(v.find("id"));
		const std::string* kind = serialization::text_of(v.find("kind"));
		if (!id || *id < 1 || *id > 255 || kind == nullptr || read.count == effects::kMaxSlots) {
			return false;
		}
		effects::SlotState& s = read.slots[read.count++];
		s.id = static_cast<effects::SlotId>(*id);
		s.kind = *kind;
		if (const serialization::Value* state = v.find("state")) {
			s.state = *state;
		}
		next = std::max(next, static_cast<uint32_t>(*id) + 1);
	}
	const uint32_t stored = chain.next_id == 0 ? 256 : chain.next_id; // as read from nextSlotId
	next = std::max(next, stored);
	read.next_id = next > 255 ? effects::SlotId{0} : static_cast<effects::SlotId>(next);
	chain = std::move(read);
	return true;
}
} // namespace deluge::instruments::modern::codec::detail

export namespace deluge::instruments::modern::codec {

/// @return @p state as its value.
template <class... Rows>
[[nodiscard]] serialization::Value encode_state(const modern::state::State<Rows...>& state) {
	auto out = serialization::Value::make_map();
	auto layers = serialization::Value::make_array();
	for (std::size_t l = 0; l < state.layer_count; ++l) {
		const auto& layer = state.layers[l];
		auto v = serialization::Value::make_map();
		std::visit(
		    [&]<class Sound>(const Sound& sound) {
			    // The row whose sound this is (only its branch is instantiated for this sound)
			    (
			        [&] {
				        if constexpr (std::same_as<Sound, typename Rows::Sound>) {
					        v.set("engine", serialization::Value::make_text(std::string{Rows::kName}));
					        v.set(std::string{Rows::kName}, RowCodec<Rows>::encode(sound));
					        v.set("cables", fp::encode_cables<Rows>(layer));
				        }
			        }(),
			        ...);
		    },
		    layer.engine);
		v.set("keys", detail::pair_of(layer.keys.low, layer.keys.high));
		v.set("velocities", detail::pair_of(detail::milli(layer.velocities.low), detail::milli(layer.velocities.high)));
		v.set("polyphony", serialization::Value::make_integer(layer.polyphony));
		// Up to the last path in use, and never fewer than two: a warp layer saves as it always has
		std::size_t used = 2;
		for (std::size_t k = 0; k < layer.wavetables.size(); ++k) {
			used = layer.wavetables[k].empty() ? used : std::max(used, k + 1);
		}
		auto tables = serialization::Value::make_array();
		for (std::size_t k = 0; k < used; ++k) {
			tables.append(serialization::Value::make_text(std::string{layer.wavetables[k].view()}));
		}
		v.set("wavetables", std::move(tables));
		v.set("lfos", fp::encode_lfos(layer));
		v.set("envelopes", fp::encode_envelopes(layer));
		// Always written, so a layer without slots empties one it is read over
		v.set("slots", detail::encode_slots(layer.slots));
		v.set("nextSlotId", serialization::Value::make_integer(layer.slots.next_id));
		layers.append(std::move(v));
	}
	out.set("layers", std::move(layers));
	out.set("priority", serialization::Value::make_integer(static_cast<int64_t>(state.priority)));
	return out;
}

/// @brief Reads one layer's value @p v into @p layer, keeping what it lacks. @return false on cables or LFOs it
/// cannot take (a name it does not know, or routings the matrix refuses).
template <class... Rows, class Layer>
[[nodiscard]] bool decode_layer(const serialization::Value& v, Layer& layer) {
	if (const std::string* engine = serialization::text_of(v.find("engine"))) {
		const std::size_t was = layer.engine.index();
		std::ignore = ((*engine == Rows::kName ? (
		                                             layer.engine.template emplace<typename Rows::Sound>(),
		                                             [&] {
			                                             // A layer that changes row starts from that row's built-in
			                                             // tables; the value's own list, read below, still wins
			                                             if (layer.engine.index() != was) {
				                                             layer.wavetables = modern::state::default_paths<Rows>();
			                                             }
			                                             if (const serialization::Value* sound =
														         v.find(std::string{Rows::kName})) {
				                                             std::ignore = RowCodec<Rows>::decode(
				                                                 *sound, std::get<typename Rows::Sound>(layer.engine));
			                                             }
		                                             }(),
		                                             true)
		                                       : false)
		               || ...);
		// Another row's cables name its params: a layer that changes row starts from the default cable
		if (layer.engine.index() != was) {
			layer.cables = {modern::state::kVelocityCable, modern::state::kEnvelopeCable};
			layer.cable_count = 2;
		}
	}
	if (const auto keys = detail::read_pair(v.find("keys"))) {
		layer.keys = {.low = static_cast<uint8_t>(std::clamp((*keys)[0], 0, 127)),
		              .high = static_cast<uint8_t>(std::clamp((*keys)[1], 0, 127))};
	}
	if (const auto vel = detail::read_pair(v.find("velocities"))) {
		layer.velocities = {.low = static_cast<float>(std::clamp((*vel)[0], 0, 1000)) / 1000.f,
		                    .high = static_cast<float>(std::clamp((*vel)[1], 0, 1000)) / 1000.f};
	}
	if (const auto poly = serialization::int_of(v.find("polyphony"))) {
		layer.polyphony = static_cast<uint8_t>(std::clamp<int32_t>(*poly, 1, modern::state::kMaxPolyphony));
	}
	if (const serialization::Value* tables = v.find("wavetables"); tables != nullptr && tables->is_array()) {
		// The array is the whole list: a slot past its end is empty (the encoder leaves trailing empties out)
		for (std::size_t k = 0; k < layer.wavetables.size(); ++k) {
			const std::string* path =
			    k < tables->items().size() ? serialization::text_of(tables->items().data() + k) : nullptr;
			layer.wavetables[k].set(path != nullptr ? std::string_view{*path} : std::string_view{});
		}
	}
	if (const serialization::Value* lfos = v.find("lfos"); lfos != nullptr && !fp::decode_lfos(*lfos, layer)) {
		return false;
	}
	if (const serialization::Value* envelopes = v.find("envelopes");
	    envelopes != nullptr && !fp::decode_envelopes(*envelopes, layer)) {
		return false;
	}
	// The slots before the cables: a slot cable names its slot's param
	if (const serialization::Value* slots = v.find("slots"); slots != nullptr) {
		// The file's next id (0: spent), or 1 when it gives none; decode_slots raises it past every slot's id
		const auto next = serialization::int_of(v.find("nextSlotId"));
		layer.slots.next_id = static_cast<effects::SlotId>(next ? std::clamp<int32_t>(*next, 0, 255) : 1);
		if (!detail::decode_slots(*slots, layer.slots)) {
			return false;
		}
	}
	bool ok = true;
	fp::with_layer_row<Rows...>(layer, [&]<class R> {
		if (const serialization::Value* cables = v.find("cables"); cables != nullptr) {
			ok = fp::decode_cables<R>(*cables, layer);
		}
		ok = ok && fp::layer_compiles<R>(layer);
	});
	return ok;
}

/// @brief Reads @p value into @p out, keeping what it lacks.
template <class... Rows>
[[nodiscard]] std::expected<void, plugin::StateError> decode_state(const serialization::Value& value,
                                                                   modern::state::State<Rows...>& out) {
	if (!value.is_map()) {
		return std::unexpected(plugin::StateError::NotAMap);
	}
	if (const serialization::Value* layers = value.find("layers"); layers != nullptr && layers->is_array()) {
		const std::size_t n = std::min(layers->items().size(), modern::state::kMaxLayers);
		for (std::size_t l = 0; l < n; ++l) {
			const serialization::Value& v = layers->items()[l];
			if (!v.is_map()) {
				return std::unexpected(plugin::StateError::NotAMap);
			}
			if (!decode_layer<Rows...>(v, out.layers[l])) {
				return std::unexpected(plugin::StateError::BadValue);
			}
		}
		out.layer_count = static_cast<uint8_t>(std::max<std::size_t>(n, 1));
	}
	if (const auto priority = serialization::int_of(value.find("priority"))) {
		out.priority = plugin::voice_priority_from(*priority);
	}
	return {};
}

} // namespace deluge::instruments::modern::codec
