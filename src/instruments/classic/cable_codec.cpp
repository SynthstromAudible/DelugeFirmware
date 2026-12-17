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

#include "instruments/classic/cable_codec.h"

#include "instruments/classic/cables.h"
#include "instruments/classic/params.h"
#include "plugin/types/param.h"
#include "serialization/tree.h"
#include "serialization/value.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace deluge::instruments::classic {

using serialization::Value;

plugin::ParamId CableState::depth() const {
	return cable_depth_id(source, destination).value_or(plugin::ParamId{});
}

namespace {

/// The destination a cable's `destination` names: a param, or unknown.
plugin::ParamId destination_of(std::string_view name) {
	if (const plugin::ParamInfo* row = plugin::find_param(kParams, name)) {
		return row->id;
	}
	return kUnknownDestination;
}

/// #5425's amount: its layered string, which makes the cable whatever its value (a legacy amount must be nonzero).
constexpr std::string_view kLayeredAmount = "amountLayered";

std::string_view text(const Value* node) {
	const std::string* t = serialization::text_of(node);
	return t != nullptr ? std::string_view(*t) : std::string_view{};
}

/// Append the cables controlling an outer cable's depth (their destination is set once the outer cable is kept), up
/// to @p limit cables in all: one short of a full set for a present route, whose own cable takes the last slot.
/// @return Whether a controller was left out because the set was full.
[[nodiscard]] bool decode_depth_controllers(const Value& depth_controlled_by, size_t first, size_t limit,
                                            std::vector<CableState>& cables, const AmountTest& contains_something) {
	for (const serialization::NamedChild& nested : serialization::children(depth_controlled_by)) {
		if (nested.name != "patchCable" || !nested.node->is_map()) {
			continue;
		}
		if (cables.size() >= limit) {
			return true;
		}
		PatchSource source = PatchSource::None;
		const Value* amount = nullptr;
		bool layered = false;
		Polarity polarity = Polarity::Bipolar;
		for (const auto& [key, value] : nested.node->entries()) {
			if (key == "source") {
				source = parse_patch_source(text(&value));
			}
			else if (key == "amount" || key == kLayeredAmount) {
				amount = &value;
				layered = key == kLayeredAmount;
			}
			else if (key == "polarity") {
				polarity = parse_polarity(text(&value));
			}
		}
		if (source == PatchSource::None || amount == nullptr || (!layered && !contains_something(*amount))) {
			continue;
		}
		const bool repeated = std::any_of(cables.begin() + static_cast<std::ptrdiff_t>(first), cables.end(),
		                                  [&](const CableState& kept) { return kept.source == source; });
		if (!repeated) {
			cables.push_back({source, plugin::ParamId{}, polarity, amount});
		}
	}
	return false;
}

} // namespace

std::vector<CableState> decode_cables(const Value& patch_cables, const AmountTest& contains_something) {
	return decode_cable_set(patch_cables, contains_something).cables;
}

namespace {

/// @brief One `patchCable` entry's fields, as decode_cable_entry reads them.
struct CableFields {
	PatchSource source{PatchSource::None};
	std::optional<plugin::ParamId> destination;
	const Value* amount{nullptr};
	bool layered{false};
	bool absent{false};
	Polarity polarity{Polarity::Bipolar};
	bool controller_left_out{false}; ///< A cable controlling its depth found the set full.
};

/// @brief The fields of the `patchCable` entry @p node; the cables controlling its depth are appended to @p cables
/// from @p first on.
CableFields read_cable_fields(const Value& node, size_t first, std::vector<CableState>& cables,
                              const AmountTest& contains_something) {
	CableFields fields;
	for (const auto& [key, value] : node.entries()) {
		if (key == "source") {
			fields.source = parse_patch_source(text(&value));
			if (fields.source == PatchSource::Aftertouch) {
				fields.polarity = Polarity::Unipolar;
			}
		}
		else if (key == "destination") {
			fields.destination = destination_of(text(&value));
		}
		else if (key == "amount" || key == kLayeredAmount) {
			fields.amount = &value;
			fields.layered = key == kLayeredAmount;
		}
		else if (key == "absent") {
			fields.absent = text(&value) == "1";
		}
		else if (key == "polarity") {
			fields.polarity = parse_polarity(text(&value));
		}
		else if (key == "depthControlledBy") {
			// A route a clip lost (absent) takes no slot, so its controllers may fill the set
			const bool lost = std::ranges::any_of(node.entries(), [](const auto& field) {
				return field.first == "absent" && text(&field.second) == "1";
			});
			fields.controller_left_out =
			    decode_depth_controllers(value, first, lost ? kMaxCables : kMaxCables - 1, cables, contains_something);
		}
	}
	return fields;
}

/// @brief Append the `patchCable` entry @p node to @p cables: the cables controlling its depth, then the cable, or
/// none of them when the cable is not kept.
/// @return Whether the cable was kept with a cable controlling its depth left out for want of room.
bool decode_cable_entry(const Value& node, std::vector<CableState>& cables, const AmountTest& contains_something) {
	const size_t first = cables.size();
	const CableFields f = read_cable_fields(node, first, cables, contains_something);
	const auto earlier = cables.begin() + static_cast<std::ptrdiff_t>(first);
	// A route a clip lost while cables still control its depth (#5425's absent="1") makes no cable of its own
	const bool held = f.absent || (f.amount != nullptr && (f.layered || contains_something(*f.amount)));
	const bool keep = f.source != PatchSource::None && f.destination.has_value() && held
	                  && (f.source != PatchSource::X || *f.destination != param::kPitch)
	                  && std::none_of(cables.begin(), earlier, [&](const CableState& kept) {
		                     return kept.source == f.source && kept.destination == *f.destination;
	                     });
	if (!keep) {
		cables.resize(first);
		return false;
	}
	const plugin::ParamId cable_depth = cable_depth_id(f.source, *f.destination).value_or(plugin::ParamId{});
	for (auto it = earlier; it != cables.end(); ++it) {
		it->destination = cable_depth;
	}
	if (!f.absent) {
		cables.push_back(
		    {.source = f.source, .destination = *f.destination, .polarity = f.polarity, .amount = f.amount});
	}
	return f.controller_left_out;
}

} // namespace

DecodedCables decode_cable_set(const Value& patch_cables, const AmountTest& contains_something) {
	DecodedCables decoded;
	for (const serialization::NamedChild& entry : serialization::children(patch_cables)) {
		const bool cable = entry.name == "patchCable" && entry.node->is_map();
		if (decoded.cables.size() >= kMaxCables) {
			// Full: a further cable is left out, and the load says so
			decoded.over_limit = decoded.over_limit || cable;
			continue;
		}
		if (cable && decode_cable_entry(*entry.node, decoded.cables, contains_something)) {
			decoded.over_limit = true;
		}
	}
	return decoded;
}

std::vector<EncodedCable> encode_cables(std::span<const CableState> records) {
	const auto controllers_of = [&](plugin::ParamId depth, EncodedCable& encoded) {
		for (size_t d = 0; d < records.size(); ++d) {
			if (records[d].destination == depth) {
				encoded.depth_controllers.push_back(
				    {.source = records[d].source, .polarity = records[d].polarity, .record = d});
			}
		}
	};
	std::vector<EncodedCable> out;
	for (size_t r = 0; r < records.size(); ++r) {
		const CableState& cable = records[r];
		if (is_cable_depth(cable.destination)) {
			// Written beneath the cable whose depth it controls; a route with no cable of its own (absent) is written
			// where its first controller is, marked absent
			const bool has_cable = std::ranges::any_of(records, [&](const CableState& other) {
				return !is_cable_depth(other.destination)
				       && cable_depth_id(other.source, other.destination) == cable.destination;
			});
			const bool first = std::ranges::none_of(
			    records.first(r), [&](const CableState& earlier) { return earlier.destination == cable.destination; });
			if (const std::optional<CableRoute> route = cable_route(cable.destination); route && !has_cable && first) {
				EncodedCable encoded{.route = *route,
				                     .polarity = Polarity::Bipolar,
				                     .record = r,
				                     .absent = true,
				                     .depth_controllers = {}};
				controllers_of(cable.destination, encoded);
				out.push_back(std::move(encoded));
			}
			continue;
		}
		EncodedCable encoded{.route = {.source = cable.source, .destination = cable.destination},
		                     .polarity = cable.polarity,
		                     .record = r,
		                     .absent = false,
		                     .depth_controllers = {}};
		if (const std::optional<plugin::ParamId> depth = cable_depth_id(cable.source, cable.destination)) {
			controllers_of(*depth, encoded);
		}
		out.push_back(std::move(encoded));
	}
	return out;
}

namespace {

/// @brief A boxed `patchCable` item holding @p cable.
serialization::Value boxed_cable(serialization::Value cable) {
	serialization::Value item = serialization::Value::make_map();
	item.set("patchCable", std::move(cable));
	return item;
}

/// @brief A depth-controlling cable's members: its source, its polarity and its `amount`.
serialization::Value controller_cable(PatchSource source, Polarity polarity, const serialization::Value& amount) {
	serialization::Value cable = serialization::Value::make_map();
	cable.set("source", serialization::Value::make_text(std::string{to_string(source)}));
	cable.set("polarity", serialization::Value::make_text(std::string{to_string(polarity)}));
	cable.set("amount", amount);
	return cable;
}

} // namespace

serialization::Value encode_cable_list(std::span<const plugin::ParamId> depths, std::span<const uint8_t> polarities,
                                       std::span<const serialization::Value> amounts) {
	std::vector<CableState> states;
	states.reserve(depths.size());
	for (size_t c = 0; c < depths.size(); ++c) {
		const std::optional<CableRoute> route = cable_route(depths[c]);
		states.push_back({.source = route ? route->source : PatchSource::None,
		                  .destination = route ? route->destination : plugin::ParamId{},
		                  .polarity = static_cast<Polarity>(polarities[c]),
		                  .amount = &amounts[c]});
	}
	serialization::Value list = serialization::Value::make_array();
	for (const EncodedCable& encoded : encode_cables(states)) {
		serialization::Value cable = serialization::Value::make_map();
		cable.set("source", serialization::Value::make_text(std::string{to_string(encoded.route.source)}));
		const plugin::ParamInfo* destination = plugin::find_param(kParams, encoded.route.destination);
		cable.set("destination", serialization::Value::make_text(
		                             std::string{destination != nullptr ? destination->file_name : "none"}));
		if (encoded.absent) {
			cable.set("absent", serialization::Value::make_text("1"));
		}
		else {
			cable.set("polarity", serialization::Value::make_text(std::string{to_string(encoded.polarity)}));
			cable.set("amount", amounts[encoded.record]);
		}
		if (!encoded.depth_controllers.empty()) {
			serialization::Value controllers = serialization::Value::make_array();
			for (const EncodedCable::Controller& controller : encoded.depth_controllers) {
				controllers.append(
				    boxed_cable(controller_cable(controller.source, controller.polarity, amounts[controller.record])));
			}
			cable.set("depthControlledBy", std::move(controllers));
		}
		list.append(boxed_cable(std::move(cable)));
	}
	return list;
}

std::vector<CableDepthLeaf> depth_leaves(std::span<const CableState> cables) {
	std::vector<CableDepthLeaf> leaves;
	leaves.reserve(cables.size());
	for (const CableState& cable : cables) {
		if (const plugin::ParamId depth = cable.depth(); depth != plugin::ParamId{} && cable.amount != nullptr) {
			leaves.push_back({.depth = depth, .amount = cable.amount});
		}
	}
	return leaves;
}

} // namespace deluge::instruments::classic
