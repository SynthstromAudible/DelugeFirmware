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

#include "base/error.h"
#include "model/action/step_label.h"

import std.compat;
import deluge.commands.history;

namespace deluge::edits {

struct Context;
class Edit;
class ReversibleEdit;

/// @brief Applies @p edit, a forward write, in a transaction of its own and commits it through the history's API
///        (model::history()): a step of its own, or @p run's while it is the newest; the step committed is labelled
///        @p label. Inside another edit's transaction it is part of that one. The caller's gate is asked with
///        @p label first: when it refuses, @p no_step says what happens (Refuse: nothing written; else the newest
///        step takes the write).
/// @return The edit's error; Error::UNSPECIFIED for a write the gate refused under Refuse; the commit's error.
[[nodiscard]] Error apply(Context& ctx, Edit& edit, model::StepLabel label, commands::Run* run = nullptr,
                          commands::NoStep no_step = commands::NoStep::FoldIntoNewest);

/// @brief As apply(Context&, Edit&, StepLabel, …), for a versioned edit whose undo is its pairs alone (CreateTrack,
///        DeleteTrack, MoveTrack). When the gate refuses, the edit applies unrecorded, and under BreakHistory the
///        history breaks. A non-versioned edit is refused (contract CmVs, Error::BUG, nothing applied); a versioned one
///        that returns an inverse breaks the history (contract CmIv): its undo is not its pairs alone.
[[nodiscard]] Error apply(Context& ctx, ReversibleEdit& edit, model::StepLabel label, commands::Run* run = nullptr,
                          commands::NoStep no_step = commands::NoStep::FoldIntoNewest);

/// @brief [interaction] Applies @p edit, a write no step holds (a param whose unautomated change undo never holds: the
///        tempo's), in a transaction under LaneWrite::Runtime: no step opens, none is folded into, and the history
///        stays. The transaction's pairs are dropped. Inside another edit's transaction it is apply(ctx, edit), part of
///        that one.
/// @return The edit's error.
[[nodiscard]] Error apply_unheld(Context& ctx, Edit& edit);

} // namespace deluge::edits
