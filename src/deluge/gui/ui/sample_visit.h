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
/// @brief A sample browser's visit: what its claims land, and the drum creator's new row and drum, are one undo step
///        once it closes, and nothing when the creator is backed out of with no sample.

#include "model/edits/reversible_edit.h"
#include "modulation/action/action_type.h"

import std.compat;

namespace deluge::edits {
class VersionVisit;
}

namespace deluge::gui::ui {

/// @brief How a sample visit closes.
enum class SampleVisitEnd : uint8_t {
	Chosen,  ///< A file was chosen: what the visit landed is one undo step.
	Left,    ///< The browser was left: what an auto-load landed stays as one step, else the visit leaves nothing.
	Dropped, ///< The drum creator was left with no sample: everything the visit landed is undone.
	ToTake,  ///< RECORD: the take's visit takes what this one landed when it opens (take_sample_visit); with no take
	         ///< following, it stands as Left leaves it (settle_sample_visit).
};

/// @brief [interaction] Opens the sample visit, its step of @p type, unless one is open already.
/// @return Whether this call opened it.
bool open_sample_visit(ActionType type);
/// @return The step the open visit's edits open, or join while it is the newest.
[[nodiscard]] deluge::edits::StepOpening sample_visit_step();
/// @brief [interaction] Closes the open visit as @p end says; nothing when none is open.
/// @return Whether a history wipe let go of what the visit landed before it, which its opener puts back.
bool close_sample_visit(SampleVisitEnd end);

/// @brief [interaction] A visit closed ToTake goes into @p take, just opened: what it landed is the take's, its preview
///        closed; with nothing landed it simply closes. Nothing when none was closed ToTake.
void take_sample_visit(deluge::edits::VersionVisit& take);
/// @brief [interaction] A visit closed ToTake that no take took stands as Left leaves it.
void settle_sample_visit();

} // namespace deluge::gui::ui
