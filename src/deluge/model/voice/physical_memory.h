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

class PhysicalPool;

/// The parts' pool, shared by all physical voices: blocks a part fits in, aligned within them.
PhysicalPool& physicalPartPool();

/// The work of a low-priority repeating task (deluge.cpp's "physical pools"): keep both pools' spares ready while a
/// Sound's in the physical mode (physicalSoundCount()), and give back the ones not needed (PhysicalPool::maintain()).
/// Main-loop context only.
void maintainPhysicalPools();

/// A physical voice's engine state (SynthMode::PHYSICAL): its two sources and the delay lines of selected strings.
/// Prepared at note-on, its part and lines taken from the pools (physical_pool.h), which allocate only when they've no
/// spare. Rendering takes a line only when a held source's string comes into use: switched to string mode, or needed by
/// a routing change. Main-loop context only.
///
/// The interface takes a part index ahead of unison, which the mode doesn't have yet, so there's only ever part 0.
class PhysicalVoiceMemory {
public:
	struct SourceRequest {
		/// The source renders: its exciter's part of the note, or its resonator's fed from elsewhere
		bool active = false;
		uint32_t baseIncrement = 0;
		bool stringSelected = false; ///< Its resonator's a string. In use only while the source's active
	};
	using SourceRequests = std::array<SourceRequest, 2>;

	PhysicalVoiceMemory() = default;
	~PhysicalVoiceMemory() { release(); }
	PhysicalVoiceMemory(const PhysicalVoiceMemory&) = delete;
	PhysicalVoiceMemory& operator=(const PhysicalVoiceMemory&) = delete;

	/// Prepare the one physical part and the strings active at this note's base pitch. Only an active source's string
	/// is selected (selectString()). Returns how many parts it has (0 if there wasn't the memory).
	int32_t prepare(const SourceRequests& requests);
	[[nodiscard]] int32_t partCount() const { return numParts_; }

	/// Part @p part's source @p source. The part must have been prepared.
	[[nodiscard]] deluge::dsp::fixed::physical::SourceState& source(int32_t part, int32_t source) {
		return parts_[part].sources[source];
	}

	/// Part @p part's source @p source's string line. Does not allocate; null if unavailable.
	[[nodiscard]] float* line(int32_t part, int32_t source) const;

	/// Remember whether a source's string is in use: selected, and its source rendering. Take a line from the pool
	/// only on a transition into use, once. A line's kept till release(), whatever's selected after.
	void selectString(int32_t part, int32_t source, bool selected);

	/// Strike or pluck every source again: a note on
	void retrigger();

	/// Give the part and its lines back to the pools
	void release();

private:
	struct alignas(16) Part {
		std::array<deluge::dsp::fixed::physical::SourceState, 2> sources;
		std::array<float*, 2> lines;          ///< kStringFront into each's storage
		std::array<void*, 2> lineAllocations; ///< Each line's block from stringLinePool()
		void* allocation;                     ///< This part's block from physicalPartPool(): it's aligned inside
		std::array<bool, 2> selectedStrings;
	};
	static_assert(sizeof(Part) % alignof(Part) == 0);

	friend PhysicalPool& physicalPartPool();

	bool acquirePart();
	static void acquireLine(Part& part, int32_t source);

	Part* parts_ = nullptr;
	int32_t numParts_ = 0;
};
