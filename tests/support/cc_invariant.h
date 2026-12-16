#pragma once

/// @file
/// @brief The CC invariant (P5-4a2c3b3): a MIDI clip's CC collection holds exactly the model list's CCs, in order, and
/// reads each CC's lane from that CC's list entry.

#include "modulation/midi/midi_param_collection.h"
#include "project/param_automation.h"

#include <cstddef>
#include <cstdint>
#include <span>

namespace deluge::test {

/// @brief Whether @p collection follows @p list: the same CCs in the same (CC) order, each lane the list entry's.
inline bool ccs_follow_list(MIDIParamCollection& collection, std::span<const project::DocMidiParam> list) {
	if (collection.params.size() != list.size()) {
		return false;
	}
	for (size_t i = 0; i < list.size(); i++) {
		if (collection.params[static_cast<int32_t>(i)].cc != list[i].cc
		    || collection.findDocParamForKey(list[i].cc) != &list[i].param) {
			return false;
		}
	}
	return true;
}

} // namespace deluge::test
