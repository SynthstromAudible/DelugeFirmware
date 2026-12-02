#pragma once

#include "project/topology/ids.h"

#include <compare>

namespace deluge::project {

/// @brief A clip's row, by the clip's id and the row's own: a synth's or a kit's, whatever drum a kit row plays.
///
/// Runtime only: a setting's owner, an Edit's target or a stored focus, never saved. It names the same row across the
/// row's move and its drum's change, and names nothing once the row goes.
struct NoteRowAddress {
	ClipId clip{};   ///< the clip, by `Clip::id()`
	NoteRowId row{}; ///< the row, by `NoteRow::row_id()`

	auto operator<=>(const NoteRowAddress&) const = default;
};

} // namespace deluge::project
