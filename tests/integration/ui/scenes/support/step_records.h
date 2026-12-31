#pragma once

/// @file
/// @brief What an undo step holds, as the scene specs count it.

#include "model/action/action.h"
#include "model/consequence/consequence.h"
#include "model/consequence/consequence_edit.h"
#include "model/edits/reversible_edit.h"

#include <cstddef>

namespace deluge::ui::scenes::spec {

/// @return How many of @p step's records hold an Edit's own way back rather than record pairs: none, where the step
///         holds what it changed as versions.
inline std::size_t inverses_in(const Action* step) {
	std::size_t count = 0;
	for (const Consequence* c = step != nullptr ? step->firstConsequence : nullptr; c != nullptr; c = c->next) {
		const deluge::edits::ReversibleEdit* inverse =
		    c->type == Consequence::CONSEQUENCE_EDIT ? static_cast<const ConsequenceEdit*>(c)->inverse() : nullptr;
		count += inverse == nullptr || inverse->merge_key() != deluge::edits::MergeKey::RECORD_PAIRS ? 1 : 0;
	}
	return count;
}

} // namespace deluge::ui::scenes::spec
