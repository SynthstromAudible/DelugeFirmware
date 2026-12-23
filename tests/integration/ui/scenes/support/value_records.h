#pragma once

/// @file
/// @brief The lanes an undo record of a param's value writes: a lane's pair in a step's record pairs
/// (project::ParamLaneRecords), a whole lane's snapshot (ConsequenceParamChange) or a clip value's (#5425's layered
/// editing records the clip value alone, as a SetClipValue).

#include "model/consequence/consequence.h"
#include "model/consequence/consequence_edit.h"
#include "model/consequence/consequence_param_change.h"
#include "model/edits/record_pairs.h"
#include "model/edits/reversible_edit.h"
#include "model/edits/set_clip_value.h"
#include "project/capture_stores.h"
#include "project/param_address.h"

#include <vector>

namespace deluge::ui::scenes::spec {

/// @return The lanes @p record writes the value of, in the order it holds them; none for a record of anything else.
inline std::vector<deluge::project::ParamAddress> value_record_addresses(const Consequence& record) {
	if (record.type == Consequence::PARAM_CHANGE) {
		return {static_cast<const ConsequenceParamChange&>(record).address};
	}
	if (record.type != Consequence::CONSEQUENCE_EDIT) {
		return {};
	}
	const auto& edit = static_cast<const ConsequenceEdit&>(record);
	if (edit.inverse() == nullptr) {
		return {};
	}
	if (edit.merge_key() == deluge::edits::MergeKey::CLIP_VALUE) {
		return {static_cast<const deluge::edits::SetClipValue*>(edit.inverse())->address()};
	}
	if (edit.merge_key() == deluge::edits::MergeKey::RECORD_PAIRS) {
		std::vector<deluge::project::ParamAddress> out;
		const auto& pairs = static_cast<const deluge::edits::RecordPairs*>(edit.inverse())->pairs();
		for (const auto& pair : pairs.of<deluge::project::ParamLaneRecords>()) {
			out.push_back(pair.key);
		}
		return out;
	}
	return {};
}

/// @return How many lanes @p record writes the value of (value_record_addresses()).
inline std::size_t value_record_count(const Consequence& record) {
	return value_record_addresses(record).size();
}

} // namespace deluge::ui::scenes::spec
