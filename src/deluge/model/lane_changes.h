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

#include <cstdint>

namespace deluge::bridge {
struct LaneTarget;
}

namespace deluge::model {

/// @brief A lane of @p lane's set changed: what follows from it, in the order the managers' notifies made it — the
/// set's
///        automation summary; the player told the written value (a set it plays, a write off the render); the view flag
///        and the clip's next event (expectEvent, scheduleNow); the delay's reaction (deferred inside a playhead move);
///        a source volume's silence crossing (setupPatching); the cable summary and reverb flag; and, for a set no
///        player plays, its reactions through the players' code (players::reactUnplayed). Every lane write's notify
///        comes here (ParamCollection::notifyParamModifiedInSomeWay forwards). Watch out: this may delete the
///        AutoParam.
/// @param oldValue          The lane's value before the change.
/// @param automationChanged Whether its automation changed.
/// @param automatedBefore   Whether it was automated before.
/// @param automatedNow      Whether it is automated now.
void onLaneChanged(const bridge::LaneTarget& lane, int32_t oldValue, bool automationChanged, bool automatedBefore,
                   bool automatedNow);

} // namespace deluge::model
