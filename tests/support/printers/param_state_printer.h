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

#include "project/backed_params.h"
#include "project/baselines.h"
#include "project/clip_params.h"
#include "project/param_automation.h"
#include "project/param_node.h"
#include "support/printers/owner_id_printer.h"
#include "support/printers/param_id_printer.h"

#include <format>
#include <optional>
#include <ostream>

/// @file
/// @brief Prints a song's param state in a failed CppSpec comparison: lanes, sets, the clip and backed stores, and the
///        owners' baselines.
///
/// CppSpec prints a value through `operator<<` when argument-dependent lookup finds one, and a type it cannot stream
/// as its address. The operators live in the types' own namespace so that lookup finds them from inside CppSpec.
/// Every spec that compares these types includes this header: whether a type streams is decided once per type in a
/// binary, so a spec linked with others that print the same type must agree with them.
namespace deluge::project {

/// @brief Prints a node as `[pos, interpolated, offset]`.
inline std::ostream& operator<<(std::ostream& os, const RelativeParamNode& node) {
	return os << std::format("[{}, {}, {}]", node.pos, node.interpolated() ? 1 : 0, node.offset());
}

/// @brief Prints a lane as its clip offset, whether its nodes are absolute, and its nodes, e.g.
///        `{clipOffset 5, absolute 0, nodes [[0, 1, 3]]}`.
inline std::ostream& operator<<(std::ostream& os, const DocAutoParam& lane) {
	os << std::format("{{clipOffset {}, absolute {}, nodes [", lane.clip_offset, lane.absolute_nodes ? 1 : 0);
	const char* separator = "";
	for (const RelativeParamNode& node : lane.nodes()) {
		os << separator << node;
		separator = " ";
	}
	return os << "]}";
}

/// @brief Prints a run of params as its first id and each lane, e.g. `{first 0, [{…} {…}]}`.
inline std::ostream& operator<<(std::ostream& os, const DocParamSet& set) {
	os << "{first " << set.first << ", [";
	const char* separator = "";
	for (const DocAutoParam& lane : set.params) {
		os << separator << lane;
		separator = " ";
	}
	return os << "]}";
}

/// @brief Prints a run of params, or `none`.
inline std::ostream& operator<<(std::ostream& os, const std::optional<DocParamSet>& set) {
	return set ? os << *set : os << "none";
}

/// @brief Prints a cable as its depth id and polarity.
inline std::ostream& operator<<(std::ostream& os, const DocCable& cable) {
	return os << "{depth " << cable.depth << ", polarity " << int{cable.polarity} << '}';
}

/// @brief Prints a param set: its plugin, each block, expression, arp, cable depths, cables and CCs.
inline std::ostream& operator<<(std::ostream& os, const DocParamManager& set) {
	os << "{plugin \"" << set.plugin.name << "\", engine [" << set.engine_params[0] << ' ' << set.engine_params[1]
	   << "], expression " << set.expression << ", arp " << set.arp << ", cableDepths [";
	const char* separator = "";
	for (const DocCableDepth& depth : set.cable_depths) {
		os << separator << '{' << depth.depth << ' ' << depth.amount << '}';
		separator = " ";
	}
	os << "], cables [";
	separator = "";
	for (const DocCable& cable : set.cables) {
		os << separator << cable;
		separator = " ";
	}
	os << "], ccs [";
	separator = "";
	for (const DocMidiParam& cc : set.midi_params) {
		os << separator << '{' << int{cc.cc} << ' ' << cc.param << '}';
		separator = " ";
	}
	return os << "]}";
}

/// @brief Prints each clip's set by clip id.
inline std::ostream& operator<<(std::ostream& os, const ClipParams& clips) {
	os << '{';
	const char* separator = "";
	for (const auto& [id, set] : clips.by_id) {
		os << separator << id << ": " << set;
		separator = ", ";
	}
	return os << '}';
}

/// @brief Prints a backed set's key as its owner and clip (`-` for the clipless set).
inline std::ostream& operator<<(std::ostream& os, const BackedParamKey& key) {
	os << '(' << key.owner << ", ";
	if (key.clip_id) {
		os << *key.clip_id;
	}
	else {
		os << '-';
	}
	return os << ')';
}

/// @brief Prints each backed set by its key.
inline std::ostream& operator<<(std::ostream& os, const BackedParams& backed) {
	os << '{';
	const char* separator = "";
	for (const auto& [key, set] : backed.by_owner) {
		os << separator << key << ": " << set;
		separator = ", ";
	}
	return os << '}';
}

/// @brief Prints one owner's table: its params, routes (amount and polarity) and CCs.
inline std::ostream& operator<<(std::ostream& os, const DocBaselines& table) {
	os << "{params [";
	const char* separator = "";
	for (const auto& [id, value] : table.params) {
		os << separator << id << '=' << value;
		separator = " ";
	}
	os << "], routes [";
	separator = "";
	for (const auto& [depth, route] : table.routes) {
		os << separator << depth << '=' << route.amount << '/' << int{route.polarity};
		separator = " ";
	}
	os << "], ccs [";
	separator = "";
	for (const auto& [cc, value] : table.ccs) {
		os << separator << int{cc} << '=' << value;
		separator = " ";
	}
	return os << "]}";
}

/// @brief Prints every owner's table.
inline std::ostream& operator<<(std::ostream& os, const Baselines& baselines) {
	os << '{';
	const char* separator = "";
	for (const auto& [owner, table] : baselines.by_owner) {
		os << separator << owner << ": " << table;
		separator = ", ";
	}
	return os << '}';
}

} // namespace deluge::project
