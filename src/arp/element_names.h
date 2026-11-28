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
/// @brief The names a param element gives the arp's params, where its owner holds an arp.

#include "arp/params.h"
#include "plugin/types/param_naming.h"

#include <array>

namespace deluge::arp {

/// @brief The arp's param names in an owner's param element: its gate, probabilities, ratchets, rhythm, spreads and
/// rate, in the file's order.
inline constexpr auto kElementNames = std::to_array<plugin::ParamElementName>({
    {.group = {}, .name = "arpeggiatorGate", .id = param::kGate},
    {.group = {}, .name = "noteProbability", .id = param::kNoteProbability},
    {.group = {}, .name = "bassProbability", .id = param::kBassProbability},
    {.group = {}, .name = "swapProbability", .id = param::kSwapProbability},
    {.group = {}, .name = "glideProbability", .id = param::kGlideProbability},
    {.group = {}, .name = "reverseProbability", .id = param::kReverseProbability},
    {.group = {}, .name = "chordProbability", .id = param::kChordProbability},
    {.group = {}, .name = "ratchetProbability", .id = param::kRatchetProbability},
    {.group = {}, .name = "ratchetAmount", .id = param::kRatchetAmount},
    {.group = {}, .name = "sequenceLength", .id = param::kSequenceLength},
    {.group = {}, .name = "chordPolyphony", .id = param::kChordPolyphony},
    {.group = {}, .name = "rhythm", .id = param::kRhythm},
    {.group = {}, .name = "spreadVelocity", .id = param::kSpreadVelocity},
    {.group = {}, .name = "spreadGate", .id = param::kSpreadGate},
    {.group = {}, .name = "spreadOctave", .id = param::kSpreadOctave},
    {.group = {}, .name = "arpeggiatorRate", .id = param::kRate},
});

} // namespace deluge::arp
