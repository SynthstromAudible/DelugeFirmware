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

#include "project/controls_codec.h"

#include "arp/params.h"
#include "plugin/types/param.h"
#include "plugin/types/param_naming.h"
#include "plugin/types/remote_controls.h"
#include "project/controller_mapping.h"
#include "project/knob_ref.h"
#include "project/param_address.h"
#include "serialization/tree.h"
#include "serialization/value.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace deluge::project {

using serialization::Value;

namespace {

using detail::ref_in;
using detail::set_ref;

/// The number of mod buttons, each with two knobs.
constexpr uint8_t kModButtons = 8;

} // namespace

std::vector<ControllerMapping> decode_controls(const Value& element, const deluge::plugin::ParamNaming& naming) {
	// Each knob's target, by its place (button * 2 + knob): the naming's page first, then the file's.
	std::array<std::optional<ParamTarget>, kModButtons * 2> targets{};
	for (const deluge::plugin::RemotePage& page : naming.knob_pages) {
		for (std::size_t which = 0; which < 2 && page.section < kModButtons; ++which) {
			if (const std::optional<deluge::plugin::ParamId> param = page.slots[which].param) {
				targets[page.section * 2 + which] = engine_target(param->value);
			}
		}
	}
	const Value* modKnobs = element.is_map() ? element.find("modKnobs") : nullptr;
	if (modKnobs != nullptr) {
		std::size_t place = 0;
		for (const Value* knob : serialization::elements_named(*modKnobs, "modKnob")) {
			const std::size_t at = place++;
			if (at >= targets.size() || !knob->is_map()) {
				continue;
			}
			const deluge::plugin::ParamRef ref = ref_in(*knob);
			// The plugin's param of the name, else the arp's (a plain name the plugin does not take); a knob that
			// names neither leaves its slot as it was
			if (std::optional<deluge::plugin::ParamId> id = naming.id_of(ref)) {
				if (naming.mod_knob_target != nullptr) {
					id = naming.mod_knob_target(*id);
				}
				targets[at] = engine_target(id->value);
			}
			else if (const std::optional<deluge::plugin::ParamId> arp =
			             ref.source.empty() ? deluge::arp::find_by_file_name(ref.param) : std::nullopt) {
				targets[at] = ParamTarget{.space = ParamSpace::ARP, .id = *arp};
			}
		}
	}
	std::vector<ControllerMapping> controls;
	for (std::size_t at = 0; at < targets.size(); ++at) {
		if (const std::optional<ParamTarget>& target = targets[at]; target.has_value()) {
			controls.push_back({.control = ModKnobControl{.button = static_cast<uint8_t>(at / 2),
			                                              .knob = static_cast<uint8_t>(at % 2)},
			                    .target = *target});
		}
	}
	return controls;
}

void encode_controls(const std::vector<ControllerMapping>& controls, const deluge::plugin::ParamNaming& naming,
                     Value& element) {
	Value modKnobs = Value::make_array();
	for (const ControllerMapping& mapping : controls) {
		Value knob = Value::make_map();
		// A mod knob's place is its position in the list: knobs before it that the model holds no target for
		// are written empty, which a reader passes over.
		const ModKnobControl& place = mapping.control;
		const size_t at = static_cast<size_t>(place.button) * 2 + place.knob;
		while (modKnobs.items().size() < at) {
			Value empty = Value::make_map();
			empty.set("modKnob", Value::make_map());
			modKnobs.append(std::move(empty));
		}
		set_ref(knob, mapping.target.space == ParamSpace::ARP
		                  ? deluge::plugin::ParamRef{.param = deluge::arp::row(mapping.target.id).info.file_name}
						  : naming.ref_of(mapping.target.id));
		Value box = Value::make_map();
		box.set("modKnob", std::move(knob));
		modKnobs.append(std::move(box));
	}
	if (!modKnobs.items().empty()) {
		element.set("modKnobs", std::move(modKnobs));
	}
}

} // namespace deluge::project
