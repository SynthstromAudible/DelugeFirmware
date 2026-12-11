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

#include "instruments/classic/params.h"
#include "serialization/tree.h"

#include <algorithm>
#include <optional>
#include <string_view>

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
void decode_depth_controllers(const Value& depth_controlled_by, size_t first, size_t limit,
                              std::vector<CableState>& cables, const AmountTest& contains_something) {
	for (const serialization::NamedChild& nested : serialization::children(depth_controlled_by)) {
		if (cables.size() >= limit) {
			break;
		}
		if (nested.name != "patchCable" || !nested.node->isMap()) {
			continue;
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
}

} // namespace

std::vector<CableState> decode_cables(const Value& patch_cables, const AmountTest& contains_something) {
	std::vector<CableState> cables;
	for (const serialization::NamedChild& entry : serialization::children(patch_cables)) {
		if (cables.size() >= kMaxCables) {
			break;
		}
		if (entry.name != "patchCable" || !entry.node->isMap()) {
			continue;
		}
		const size_t first = cables.size();
		PatchSource source = PatchSource::None;
		std::optional<plugin::ParamId> destination;
		const Value* amount = nullptr;
		bool layered = false;
		bool absent = false;
		Polarity polarity = Polarity::Bipolar;
		for (const auto& [key, value] : entry.node->entries()) {
			if (key == "source") {
				source = parse_patch_source(text(&value));
				if (source == PatchSource::Aftertouch) {
					polarity = Polarity::Unipolar;
				}
			}
			else if (key == "destination") {
				destination = destination_of(text(&value));
			}
			else if (key == "amount" || key == kLayeredAmount) {
				amount = &value;
				layered = key == kLayeredAmount;
			}
			else if (key == "absent") {
				absent = text(&value) == "1";
			}
			else if (key == "polarity") {
				polarity = parse_polarity(text(&value));
			}
			else if (key == "depthControlledBy") {
				// A route a clip lost (absent) takes no slot, so its controllers may fill the set
				const bool lost = std::ranges::any_of(entry.node->entries(), [](const auto& field) {
					return field.first == "absent" && text(&field.second) == "1";
				});
				decode_depth_controllers(value, first, lost ? kMaxCables : kMaxCables - 1, cables, contains_something);
			}
		}
		const auto earlier = cables.begin() + static_cast<std::ptrdiff_t>(first);
		// A route a clip lost while cables still control its depth (#5425's absent="1") makes no cable of its own
		const bool held = absent || (amount != nullptr && (layered || contains_something(*amount)));
		const bool keep = source != PatchSource::None && destination.has_value() && held
		                  && (source != PatchSource::X || *destination != param::kPitch)
		                  && std::none_of(cables.begin(), earlier, [&](const CableState& kept) {
			                     return kept.source == source && kept.destination == *destination;
		                     });
		if (!keep) {
			cables.resize(first);
			continue;
		}
		const plugin::ParamId cable_depth = cable_depth_id(source, *destination).value_or(plugin::ParamId{});
		for (auto it = earlier; it != cables.end(); ++it) {
			it->destination = cable_depth;
		}
		if (!absent) {
			cables.push_back({.source = source, .destination = *destination, .polarity = polarity, .amount = amount});
		}
	}
	return cables;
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
