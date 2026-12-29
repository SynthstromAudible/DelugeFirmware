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

#include "project/param_encode.h"

#include "plugin/types/param.h"
#include "plugin/types/param_naming.h"
#include "plugin/types/set_layout.h"
#include "project/automation_codec.h"
#include "project/baseline_names.h"
#include "project/baselines.h"
#include "project/expression_names.h"
#include "project/param_automation.h"
#include "project/param_layers.h"

import std.compat;
import deluge.serialization.value;
import deluge.note_devices.arp.params;

namespace deluge::project {

using serialization::Value;

namespace {

using Member = plugin::SetMember;

/// @brief The arp lanes a set with no arp writes: a kit arp's starts, which nothing plays.
const DocParamSet& kit_arp_starts() {
	static const DocParamSet starts = [] {
		DocParamSet set{.first = plugin::ParamId{0},
		                .params = std::vector<DocAutoParam>(note_devices::arp::params::kParamCount)};
		for (std::size_t i = 0; i < note_devices::arp::params::kParamCount; ++i) {
			set_base(set.params[i], kUnownedBaseline,
			         note_devices::arp::params::default_value(note_devices::arp::params::Owner::Kit,
			                                                  note_devices::arp::params::id_at(i)));
		}
		return set;
	}();
	return starts;
}

/// @brief Writes one set's members into a map, a group element at a time.
class SetWriter {
public:
	SetWriter(const DocParamManager& set, const SetEncode& how) : set_{&set}, how_{&how} {}

	void write(const Member& member) {
		if (member.group != group_name_) {
			end_group();
			if (!member.group.empty()) {
				group_name_ = member.group;
				group_ = Value::make_map();
			}
		}
		switch (member.space) {
		case Member::Space::Param:
			write_param(member);
			break;
		case Member::Space::ArpRows:
		case Member::Space::ArpRate:
			write_arp(member.space == Member::Space::ArpRate);
			break;
		case Member::Space::Cables:
			write_cables();
			break;
		}
	}

	[[nodiscard]] Value take() {
		end_group();
		return std::move(out_);
	}

private:
	/// @brief Where the member being written goes: its group element, or the set's.
	Value& target() { return group_name_.empty() ? out_ : group_; }

	void end_group() {
		if (!group_name_.empty()) {
			out_.set(std::string{group_name_}, std::move(group_));
			group_name_ = {};
		}
	}

	void write_param(const Member& member) {
		const DocAutoParam* lane = set_->findEngineParam(member.id);
		if (lane == nullptr) {
			return;
		}
		if (held(*lane) && (member.rule != Member::Rule::Live || how_->live(member.id))) {
			target().set(std::string{member.name}, encode_layered_lane(*lane, how_->with_nodes));
		}
	}

	void write_arp(bool rate) {
		const DocParamSet& lanes = set_->arp ? *set_->arp : kit_arp_starts();
		const bool with_nodes = how_->with_nodes && set_->arp.has_value();
		for (const plugin::ParamElementName& row : note_devices::arp::params::kElementNames) {
			if ((row.id == note_devices::arp::params::kRate) != rate) {
				continue;
			}
			if (const DocAutoParam* lane = lanes.find(row.id); lane != nullptr && held(*lane)) {
				target().set(std::string{row.name}, encode_layered_lane(*lane, with_nodes));
			}
		}
	}

	void write_cables() {
		if (how_->instruments == nullptr || how_->instruments->encode_cable_list == nullptr) {
			return;
		}
		std::vector<plugin::ParamId> depths;
		std::vector<uint8_t> polarities;
		std::vector<Value> amounts;
		for (const DocCable& cable : set_->cables) {
			// A set's cable list names a cable as the instrument's codec does
			const plugin::ParamId depth = how_->instruments->depth_of_cable != nullptr
			                                  ? how_->instruments->depth_of_cable(cable.depth)
			                                  : cable.depth;
			if (!how_->live(depth)) {
				continue; // a cable is saved while the param its chain roots at is
			}
			const auto lane = std::ranges::find(set_->cable_depths, depth, &DocCableDepth::depth);
			depths.push_back(depth);
			polarities.push_back(cable.polarity);
			amounts.push_back(encode_layered_lane(lane != set_->cable_depths.end() ? lane->amount : DocAutoParam{},
			                                      how_->with_nodes));
		}
		Value list = how_->instruments->encode_cable_list(depths, polarities, amounts);
		if (!list.items().empty()) {
			target().set("patchCables", std::move(list));
		}
	}

	const DocParamManager* set_;
	const SetEncode* how_;
	Value out_ = Value::make_map();
	std::string_view group_name_;
	Value group_ = Value::make_map();
};

/// @brief Whether @p lane holds something away from @p neutral: automation, or a value other than it.
bool contains_something(const DocAutoParam& lane, int32_t neutral) {
	return !lane.nodes().empty() || base_value(kUnownedBaseline, lane) != neutral;
}

} // namespace

Value encode_set(const DocParamManager& set, const SetEncode& how) {
	SetWriter writer{set, how};
	if (how.naming != nullptr) {
		for (const Member& member : how.naming->layout) {
			writer.write(member);
		}
	}
	return writer.take();
}

std::optional<Value> encode_expression_data(const DocParamSet& expression, bool with_nodes) {
	std::optional<Value> element;
	for (const plugin::ParamElementName& row : kExpressionWrittenNames) {
		const DocAutoParam* lane = expression.find(row.id);
		if (lane == nullptr || !contains_something(*lane, 0)) {
			continue;
		}
		if (!element) {
			element = Value::make_map();
		}
		if (held(*lane)) {
			element->set(std::string{row.name}, encode_layered_lane(*lane, with_nodes));
		}
	}
	return element;
}

std::optional<Value> encode_midi_params(std::span<const DocMidiParam> ccs, bool with_nodes) {
	if (ccs.empty()) {
		return std::nullopt;
	}
	Value element = Value::make_map();
	for (const DocMidiParam& cc : ccs) {
		Value param = Value::make_map();
		param.set("cc", cc.cc == kNoCc ? Value::make_text("none") : Value::make_integer(cc.cc));
		// The CC entry stays (it is structure); its value only while held
		if (held(cc.param)) {
			param.set("value", encode_layered_lane(cc.param, with_nodes));
		}
		element.set("param", std::move(param));
	}
	return element;
}

namespace {

/// @brief Set @p tag in @p into to @p members when it holds any.
void set_tag(Value& into, std::string_view tag, Value members) {
	if (!members.entries().empty()) {
		into.set(std::string{tag}, std::move(members));
	}
}

/// @brief A table's params as @p naming names them, a sound's split into its first block's and the rest.
void encode_params(const DocBaselines& table, BaselineHolder holder, const plugin::ParamNaming& naming,
                   EncodedBaselines& out) {
	Value first = Value::make_map();
	Value rest = Value::make_map();
	for (const auto& [id, value] : table.params) {
		if (value == 0) {
			continue;
		}
		const plugin::ParamInfo* info = plugin::find_param(naming.params, id);
		if (info == nullptr) {
			out.unnamed = true;
			continue;
		}
		const bool first_block = !naming.blocks.empty() && naming.blocks.front().contains(id);
		Value& tag = holder == BaselineHolder::Sound && first_block ? first : rest;
		tag.set(std::string{info->file_name}, Value::make_integer(value));
	}
	set_tag(out.members, kFirstBlockParamsTag, std::move(first));
	set_tag(out.members, kRestParamsTag, std::move(rest));
}

/// @brief A sound's routes: each nonzero amount, and each polarity other than bipolar, under its route key.
void encode_routes(const DocBaselines& table, std::string (*route_key)(plugin::ParamId depth), EncodedBaselines& out) {
	Value amounts = Value::make_map();
	Value polarities = Value::make_map();
	constexpr uint8_t kBipolar = RouteBaseline{}.polarity;
	constexpr uint8_t kUnipolar = 0;
	for (const auto& [depth, route] : table.routes) {
		const std::string key = route_key(depth);
		if (key.empty()) {
			out.unnamed = out.unnamed || route.amount != 0 || route.polarity != kBipolar;
			continue;
		}
		if (route.amount != 0) {
			amounts.set(key, Value::make_integer(route.amount));
		}
		if (route.polarity != kBipolar) {
			polarities.set(key, Value::make_text(route.polarity == kUnipolar ? "unipolar" : "bipolar"));
		}
	}
	set_tag(out.members, kRouteAmountsTag, std::move(amounts));
	set_tag(out.members, kRoutePolaritiesTag, std::move(polarities));
}

} // namespace

EncodedBaselines encode_baselines(const DocBaselines& table, BaselineHolder holder, const plugin::ParamNaming* naming,
                                  std::string (*route_key)(plugin::ParamId depth)) {
	EncodedBaselines out{.members = Value::make_map(), .unnamed = false};
	if (holder == BaselineHolder::Midi) {
		Value ccs = Value::make_map();
		for (const auto& [cc, value] : table.ccs) {
			if (value != 0) {
				ccs.set(cc_key(cc), Value::make_integer(value));
			}
		}
		set_tag(out.members, kCcValuesTag, std::move(ccs));
		return out;
	}
	if (naming != nullptr) {
		encode_params(table, holder, *naming, out);
	}
	if (holder == BaselineHolder::Sound && route_key != nullptr) {
		encode_routes(table, route_key, out);
	}
	return out;
}

} // namespace deluge::project
