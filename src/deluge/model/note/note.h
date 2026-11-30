/*
 * Copyright © 2014-2023 Synthstrom Audible Limited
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

#include "model/positionable.h"
#include "music/anchor_marker.h"
#include "project/iterance.h"
#include "project/note_probability.h"
#include <cstdint>

class Note : public Positionable {
public:
	Note();

	inline void setLength(int32_t newLength) { length = newLength; }

	inline int32_t getLength() { return length; }

	inline void setVelocity(int32_t newVelocity) { velocity = newVelocity; }

	inline int32_t getVelocity() { return velocity; }

	inline void setLift(int32_t newLift) { lift = newLift; }

	inline int32_t getLift() { return lift; }

	inline void setProbability(int32_t newProbability) { probability = newProbability; }

	inline int32_t getProbability() { return probability; }

	inline void setIterance(deluge::project::Iterance newIterance) { iterance = newIterance; }

	inline deluge::project::Iterance getIterance() { return iterance; }

	inline void setFill(int32_t newFill) { fill = newFill; }

	inline int32_t getFill() { return fill; }

	inline bool isDrone(int32_t effectiveLength) { return (pos == 0 && length == effectiveLength); }

	//	void writeToFile();
	int32_t length{};
	uint8_t velocity{};
	uint8_t probability{};
	deluge::project::Iterance iterance;
	uint8_t fill{};
	/// Lift is noteOff velocity.
	uint8_t lift{};
	/// What the note remembers of the in-key note it hangs off in a scale-mode clip, when the key cannot derive it
	/// (music/accidentals.h). Written by scale changes; a note moved by hand starts derived again. Copied wherever a
	/// note's fields are copied one by one, and saved as the row's `noteAnchors`. Sits in what was trailing padding.
	deluge::music::AnchorMarker anchor{};

	// Understanding the probability field: the first bit says whether it's based on a previous one.
	// So take the rightmost 7 bits. If that's greater than deluge::project::kProbabilityValueCount (20),
};

#if defined(__arm__)
static_assert(sizeof(Note) == 24, "Note grew: the anchor marker must fit its trailing padding");
#endif
