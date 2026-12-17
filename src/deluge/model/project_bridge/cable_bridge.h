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

#include "definitions_cxx.hpp" // Error
#include "project/param_automation.h"
#include "serialization/value.h"

#include <cstdint>

#include <vector>

class PatchCableSet;

namespace deluge::bridge {

/// @brief An automation leaf (a cable's `amount`) read as `AutoParam::readFromFile` reads it: the `0x…` value and
/// any nodes up to @p readAutomationUpToPos. #5425's layered string (`amountLayered`) reads as its clip value, over
/// baseline 0 until the song's baselines are taken, and its nodes; one it cannot read is an empty amount.
/// @param leaf                  The automation leaf.
/// @param readAutomationUpToPos Automation nodes past this position are not read.
/// @param failure               Where a layered curve memory cannot hold reports INSUFFICIENT_RAM, unless it holds an
///                              error already; may be null.
/// @return The decoded automation.
[[nodiscard]] deluge::project::DocAutoParam amountOf(const deluge::serialization::Value& leaf,
                                                     int32_t readAutomationUpToPos, Error* failure = nullptr);

/// @brief Whether an automation leaf holds something: a non-zero value or automation (`AutoParam::containsSomething`
/// with a neutral value of 0), read up to @p readAutomationUpToPos. The test the Deluge instrument's cable decoder is
/// given.
/// @param leaf                  The automation leaf.
/// @param readAutomationUpToPos Automation nodes past this position are not read.
/// @return True if the leaf holds a non-zero value or any automation nodes.
[[nodiscard]] bool containsSomething(const deluge::serialization::Value& leaf,
                                     int32_t readAutomationUpToPos = 2147483647);

/// @brief Fill @p set with the cables of a `patchCables` node, as the Deluge instrument decodes them: each cable's
/// source, destination, polarity and depth (value, and automation up to @p readAutomationUpToPos).
/// @param set                   The cable set to fill; its existing cables are dropped first.
/// @param patchCables           The `patchCables` node.
/// @param readAutomationUpToPos Automation nodes past this position are not read.
/// @param failure               As amountOf's.
void loadCables(PatchCableSet& set, const deluge::serialization::Value& patchCables, int32_t readAutomationUpToPos,
                Error* failure = nullptr);

/// @brief The lanes of the cable depths @p patchCables holds, as loadCables reads them: the instrument's cables (its
/// decode_cables), each with its depth's lane read up to @p readAutomationUpToPos; a cable whose depth has no id has no
/// lane. The model's instrument codec reads a sound's cables so.
/// @param patchCables           The `patchCables` node.
/// @param readAutomationUpToPos The automation bound in ticks.
/// @return The lanes, in the cables' order.
[[nodiscard]] std::vector<deluge::project::DocCableDepth>
decodeCableDepths(const deluge::serialization::Value& patchCables, int32_t readAutomationUpToPos);

/// @brief The cables @p patchCables holds as a load keeps them (as loadCables appends them), each by its depth id and
/// polarity: the model's cable list of a decoded set.
[[nodiscard]] std::vector<deluge::project::DocCable> decodeCableList(const deluge::serialization::Value& patchCables,
                                                                     int32_t readAutomationUpToPos);

} // namespace deluge::bridge
