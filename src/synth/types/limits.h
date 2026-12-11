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
/// @brief The synth's limits: how many of each part a sound has, and the indices of its LFO slots and bend ranges.
/// `definitions_cxx.hpp` re-exports them to the app under the same names, and defines the app's `LFO_ID` and
/// `BendRange` enumerators from the indices.

#include "synth/types/osc_type.h" // kSourceCount

#include <cstddef>
#include <cstdint>

namespace deluge::synth {

inline constexpr int32_t kNumEnvelopes = 4;            ///< A sound's envelopes; the first shapes its amplitude
inline constexpr int32_t kNumModulators = 2;           ///< The FM modulators a sound has beside its two carriers
inline constexpr int32_t kMaxNumVoicesUnison = 8;      ///< The most unison parts a voice plays
inline constexpr int32_t kNumExpressionDimensions = 3; ///< MPE's three: pitch bend (X), slide (Y), pressure (Z)
inline constexpr int32_t kNumSources = static_cast<int32_t>(kSourceCount); ///< The oscillator sources, as an int

/// @name The LFO slots
/// A sound's four LFOs by slot: 1 and 3 are global to the sound, 2 and 4 run per voice from its note-on.
/// @{
inline constexpr std::size_t kLfo1 = 0;
inline constexpr std::size_t kLfo2 = 1;
inline constexpr std::size_t kLfo3 = 2;
inline constexpr std::size_t kLfo4 = 3;
inline constexpr std::size_t kLfoSlots = 4;
/// @}

/// @name The bend ranges
/// The two indices of a block's `bend_ranges`: the whole sound's, and a note's own (MPE's per-finger).
/// @{
inline constexpr std::size_t kBendRangeMain = 0;
inline constexpr std::size_t kBendRangeFingerLevel = 1;
/// @}

} // namespace deluge::synth
