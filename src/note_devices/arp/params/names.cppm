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

module;

#include "plugin/types/param_naming.h"

/// @file
/// @brief The names a param element gives the arp's params, where its owner holds an arp.
export module deluge.note_devices.arp.params:names;

import std;
import :table;

export namespace deluge::note_devices::arp::params {

/// @brief The arp's param names in an owner's param element: its gate, probabilities, ratchets, rhythm, spreads and
/// rate, in the file's order.
constexpr auto kElementNames = std::to_array<plugin::ParamElementName>({
    {.group = {}, .name = "arpeggiatorGate", .id = kGate},
    {.group = {}, .name = "noteProbability", .id = kNoteProbability},
    {.group = {}, .name = "bassProbability", .id = kBassProbability},
    {.group = {}, .name = "swapProbability", .id = kSwapProbability},
    {.group = {}, .name = "glideProbability", .id = kGlideProbability},
    {.group = {}, .name = "reverseProbability", .id = kReverseProbability},
    {.group = {}, .name = "chordProbability", .id = kChordProbability},
    {.group = {}, .name = "ratchetProbability", .id = kRatchetProbability},
    {.group = {}, .name = "ratchetAmount", .id = kRatchetAmount},
    {.group = {}, .name = "sequenceLength", .id = kSequenceLength},
    {.group = {}, .name = "chordPolyphony", .id = kChordPolyphony},
    {.group = {}, .name = "rhythm", .id = kRhythm},
    {.group = {}, .name = "spreadVelocity", .id = kSpreadVelocity},
    {.group = {}, .name = "spreadGate", .id = kSpreadGate},
    {.group = {}, .name = "spreadOctave", .id = kSpreadOctave},
    {.group = {}, .name = "arpeggiatorRate", .id = kRate},
});

} // namespace deluge::note_devices::arp::params
