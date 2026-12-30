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

#include "modulation/arpeggiator.h"

import std.compat;

#ifdef DELUGE_HOST
namespace deluge {
/// @brief A read of an output's or a drum's plays before anything set them: counted when on the render
///        (render_plays_unseeded(), util/render_model_writes.h).
void note_plays_unseeded() noexcept;
} // namespace deluge
#endif

namespace deluge::model {

/// @brief What the render plays from one kit row: its MIDI or gate channel, its MIDI note, its arp's settings and what
///        its record holds of what the arp generated.
struct DrumPlays {
	uint8_t channel{0}; ///< A MIDI or gate row's.
	uint8_t note{0};    ///< A MIDI row's.
	/// The arp's settings. A sound row's host values are not what it plays (its arp values are its ArpParamSet's):
	/// they hold the defaults here and in the engine alike.
	ArpSettings arp;
	/// What the record holds of what the arp generated (a file's locked values and note pattern, or what a removed
	/// row's arp had generated), when it holds that. The render's arp takes it when it changes (Drum::playFrom), and
	/// generates on from there.
	std::optional<ArpGeneratedState> generated;

	bool operator==(const DrumPlays&) const = default;
};

/// @brief What the render reads of a kit row's plays outside its arp, which holds the rest (Drum::playFrom): kept
///        apart so a take copies a row's channel and note, not its arp's state again.
struct DrumPlayed {
	uint8_t channel{0}; ///< A MIDI or gate row's.
	uint8_t note{0};    ///< A MIDI row's.

	bool operator==(const DrumPlayed&) const = default;
};

} // namespace deluge::model
