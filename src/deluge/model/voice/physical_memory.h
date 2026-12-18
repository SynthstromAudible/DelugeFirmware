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

/// A physical voice's engine state (SynthMode::PHYSICAL): its two sources and the delay lines of selected strings.
/// Prepared at note-on, so rendering doesn't allocate except when a held source changes to string mode.
class PhysicalVoiceMemory {
public:
	struct SourceRequest {
		bool active = false;
		uint32_t baseIncrement = 0;
		bool stringSelected = false;
	};
	using SourceRequests = std::array<SourceRequest, 2>;

	PhysicalVoiceMemory() = default;
	~PhysicalVoiceMemory() { release(); }
	PhysicalVoiceMemory(const PhysicalVoiceMemory&) = delete;
	PhysicalVoiceMemory& operator=(const PhysicalVoiceMemory&) = delete;

	/// Prepare the one physical part and the strings active at this note's base pitch. Returns how many parts fit.
	int32_t prepare(const SourceRequests& requests);
	[[nodiscard]] int32_t partCount() const { return numParts_; }

	/// Part @p part's source @p source. The part must have been prepared.
	[[nodiscard]] deluge::dsp::fixed::physical::SourceState& source(int32_t part, int32_t source) {
		return parts_[part].sources[source];
	}

	/// Part @p part's limiter. The part must have been prepared
	[[nodiscard]] deluge::dsp::fixed::physical::LimiterState& limiter(int32_t part) { return parts_[part].limiter; }

	/// Part @p part's source @p source's string line. Does not allocate; null if unavailable.
	[[nodiscard]] float* line(int32_t part, int32_t source) const;

	/// Remember a selected string; allocate one supplemental line only on a transition to string mode.
	void selectString(int32_t part, int32_t source, bool selected);

	/// Strike or pluck every source again: a note on
	void retrigger();

	void release();

private:
	struct alignas(16) Part {
		std::array<deluge::dsp::fixed::physical::SourceState, 2> sources;
		std::array<float*, 2> lines;                  ///< kStringFront into each's storage
		std::array<void*, 2> supplementalAllocations; ///< Original blocks, when a line wasn't in allocation_
		std::array<bool, 2> selectedStrings;
		deluge::dsp::fixed::physical::LimiterState limiter;
	};
	static_assert(sizeof(Part) % alignof(Part) == 0);

	bool allocateBlock(uint8_t lineMask);
	static float* allocateSupplementalLine(Part& part, int32_t source);

	void* allocation_ = nullptr; ///< Original block: parts_ may be aligned inside it
	Part* parts_ = nullptr;
	int32_t numParts_ = 0;
};
