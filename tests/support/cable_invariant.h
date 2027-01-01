#pragma once

/// @file
/// @brief The player invariant of model-first cables (P5-4a2c3b2): a set that has followed its model list holds, in its
/// compiled order, exactly the compile of that list, and plays the routing that compile makes.

#include "instruments/classic/cable_records.h"
#include "modulation/patch/compiled_routing.h"
#include "modulation/patch/patch_cable_set.h"

#include <bitset>
#include <cstddef>
#include <cstdint>
#include <optional>

import deluge.instruments.classic.patch;
import deluge.instruments.classic.audio.matrix;

namespace deluge::test {

/// @brief Whether @p set's compiled records are the compile of its list (the usable cables those the set holds usable),
/// and its routing is the routing that compile makes. A set with no routing yet holds no cables.
[[nodiscard]] inline bool cables_follow_list(const PatchCableSet& set) {
	const instruments::classic::CableRecords list = set.cableRecords();
	const auto records = set.records().records();
	if (list.size() != records.size()) {
		return false;
	}
	// Usability by identity, from the set's own compile.
	const auto usable_at = [&](const instruments::classic::patch::CableRecord& cable) {
		const std::optional<size_t> at = set.records().find(cable.source, cable.target);
		return at && *at < static_cast<size_t>(set.numUsablePatchCables);
	};
	std::bitset<instruments::classic::patch::kMaxCables> usable;
	for (size_t i = 0; i < list.size(); i++) {
		usable[i] = usable_at(list[i]);
	}
	const instruments::classic::audio::matrix::RoutingBuild build =
	    instruments::classic::audio::matrix::compile_routing(list.records(), usable);
	for (size_t c = 0; c < build.num_cables; c++) {
		const instruments::classic::patch::CableRecord& want = list[build.order[c]];
		if (records[c].source != want.source || records[c].target != want.target
		    || records[c].polarity != want.polarity) {
			return false;
		}
	}
	if (build.num_usable != set.numUsablePatchCables) {
		return false;
	}
	if (set.compiled() == nullptr) {
		return records.empty();
	}
	// The routing is the one the compiled records make.
	std::bitset<instruments::classic::patch::kMaxCables> compiledUsable;
	for (size_t c = 0; c < static_cast<size_t>(set.numUsablePatchCables); c++) {
		compiledUsable[c] = true;
	}
	const instruments::classic::audio::matrix::RoutingBuild played =
	    instruments::classic::audio::matrix::compile_routing(records, compiledUsable);
	return set.compiled()->routes_as(played, static_cast<uint8_t>(records.size()));
}

} // namespace deluge::test
