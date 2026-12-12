#pragma once

/// @file
/// @brief The lane an undo record of a param's value writes: a whole lane's snapshot (ConsequenceParamChange) or a
/// clip value's (#5425's layered editing records the clip value alone, as a SetClipValue).

#include "model/consequence/consequence.h"
#include "model/consequence/consequence_edit.h"
#include "model/consequence/consequence_param_change.h"
#include "model/edits/reversible_edit.h"
#include "model/edits/set_clip_value.h"
#include "project/param_address.h"

#include <optional>

namespace deluge::ui::scenes::spec {

/// @return The lane @p record writes the value of, or none for a record of anything else.
inline std::optional<deluge::project::ParamAddress> value_record_address(const Consequence& record) {
	if (record.type == Consequence::PARAM_CHANGE) {
		return static_cast<const ConsequenceParamChange&>(record).address;
	}
	if (record.type == Consequence::CONSEQUENCE_EDIT) {
		const auto& edit = static_cast<const ConsequenceEdit&>(record);
		if (edit.merge_key() == deluge::edits::MergeKey::CLIP_VALUE && edit.inverse() != nullptr) {
			return static_cast<const deluge::edits::SetClipValue*>(edit.inverse())->address();
		}
	}
	return std::nullopt;
}

} // namespace deluge::ui::scenes::spec
