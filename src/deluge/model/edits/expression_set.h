#pragma once

#include "project/param_address.h"

import std.compat;

class Song;

namespace deluge::edits {

/// @brief The expression set @p lane's owner lacks, made and written into its manager record's part inside the
/// structure
///        step (edits::in_structure_step: the open step, else a parameter change's), so one undo takes back the set
///        with the write that needed it: the manager's pair takes the part away and its follower the set
///        (bridge::follow_expression_set).
/// @return Whether the owner holds a set now.
bool make_expression_set(::Song& song, const project::ParamAddress& lane);

} // namespace deluge::edits
