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

/// @file
/// @brief How a plugin's param element is laid out in a layered file: its members in the order the element holds
/// them, and which of them a save writes.

#include "plugin/types/param.h"

#include <cstdint>
#include <string_view>

namespace deluge::plugin {

/// @brief One member of a param element as a layered file holds it: a lane, a lane of a group element (`envelope1`'s
/// `attack`), or where the element's arp lanes or cables go. Only a Param member has a group, a name and an id.
struct SetMember {
	/// @brief What the member is: one of the plugin's params, or where the element holds something the plugin does not
	/// name. The arp's members are the arp's names (arp/element_names.h); a set with no arp writes a kit arp's starts
	/// there, with no nodes.
	enum class Space : uint8_t {
		Param,   ///< one of the plugin's own params
		ArpRows, ///< the arp's members but its rate, in the arp's order
		ArpRate, ///< the arp's rate
		Cables,  ///< the element's `patchCables`, as the instrument writes them
	};
	/// @brief When a save writes the member.
	enum class Rule : uint8_t {
		Held, ///< while its lane is held (project::held): a lane at its baseline is no entry
		Live, ///< while held and live in the instrument's configuration (LiveTargets)
	};

	std::string_view group; ///< the group element it is in, or empty for a flat member
	std::string_view name;  ///< its key
	ParamId id{};           ///< its lane's param, in its space
	Space space{Space::Param};
	Rule rule{Rule::Held};
};

/// @brief Which params and cable depths are live in an instrument's configuration: a sound's synth mode parks the
/// params of the engines it does not play. A default one finds every target live.
struct LiveTargets {
	/// Whether @p target (a param or a cable depth) is live, for the configuration @p data points at.
	bool (*is_live)(const void* data, ParamId target){nullptr};
	const void* data{nullptr};

	[[nodiscard]] bool operator()(ParamId target) const { return is_live == nullptr || is_live(data, target); }
};

} // namespace deluge::plugin
