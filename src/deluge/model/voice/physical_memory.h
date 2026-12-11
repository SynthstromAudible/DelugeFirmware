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

#include "dsp/fixed/osc/physical/state.h"
#include <array>
#include <cstdint>

/// A physical voice's engine state (SynthMode::PHYSICAL): each unison part's two sources, and the delay lines of any
/// strings among them. Allocated when the voice first renders in that mode, rather than kept in its unison parts, so
/// voices of other modes don't carry it; a string's line (8 KB) only once it's asked for. Freed with the voice.
class PhysicalVoiceMemory {
public:
	PhysicalVoiceMemory() = default;
	~PhysicalVoiceMemory() { release(); }
	PhysicalVoiceMemory(const PhysicalVoiceMemory&) = delete;
	PhysicalVoiceMemory& operator=(const PhysicalVoiceMemory&) = delete;

	/// Room for at least @p numParts unison parts, keeping those there are. Returns how many parts there's room for:
	/// fewer if there wasn't the memory
	int32_t reserve(int32_t numParts);

	/// Unison part @p part's source @p source. The part must be reserved
	[[nodiscard]] deluge::dsp::fixed::physical::SourceState& source(int32_t part, int32_t source) {
		return parts_[part].sources[source];
	}

	/// Unison part @p part's source @p source's string line, allocated and silent the first time it's asked for. Null
	/// if there isn't the memory
	float* line(int32_t part, int32_t source) {
		float*& line = parts_[part].lines[source];
		return line != nullptr ? line : allocateLine(line);
	}

	/// Strike or pluck every source again: a note on
	void retrigger();

	void release();

private:
	struct Part {
		std::array<deluge::dsp::fixed::physical::SourceState, 2> sources;
		std::array<float*, 2> lines; ///< kStringFront into each's storage
	};

	static float* allocateLine(float*& line);

	Part* parts_ = nullptr;
	int32_t numParts_ = 0;
};
