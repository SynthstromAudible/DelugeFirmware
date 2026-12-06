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

#include "definitions_cxx.hpp"
#include "modulation/params/cable_structure.h"
#include "project/lane_view.h"
#include "synth/modulation/cable.h"

#include <atomic>
#include <cstdint>
#include <optional>
#include <span>

namespace deluge::modulation {

#if ALPHA_OR_BETA_VERSION
/// [render] or [interaction] The bytes of every published lane and snapshot not yet freed.
extern std::atomic<uint32_t> publishedBytes;
#endif

/// @brief One lane as the render plays it: its base and nodes, immutable once made. One allocation in SDRAM, the nodes
///        after the header.
struct PublishedLane {
	int32_t base;
	uint32_t count;

	/// @brief The lane as a read-only view.
	[[nodiscard]] project::LaneView view() const;
	/// @brief Whether it holds exactly @p lane: the same base and the same nodes.
	[[nodiscard]] bool equals(const project::DocAutoParam& lane) const;

	/// @brief [interaction] A copy of @p lane.
	/// @return The copy, or nullptr when out of memory.
	static const PublishedLane* copyOf(const project::DocAutoParam& lane);
	/// @brief Free a lane made by copyOf(); the destroy function AudioEngine::retireMemory() takes.
	static void destroy(void* lane);
};

/// @brief A collection's lanes as the render plays them, immutable once published: each lane that has nodes, by its
///        paramId, which no re-patch or MIDI learn changes, and every lane's base by the same key. One allocation in
///        SDRAM: the header, the entries, then the bases.
struct alignas(alignof(void*)) LaneSnapshot {
	struct Entry {
		int32_t key; ///< the lane's paramId
		const PublishedLane* lane;
	};

	/// One lane's base, nodes or not.
	struct Base {
		int32_t key; ///< the lane's paramId
		int32_t value;
	};
	uint32_t count;      ///< entries, ascending by key; only lanes with nodes
	uint32_t baseCount;  ///< bases, ascending by key; every lane
	uint32_t cableCount; ///< a cable set's records, in its routing's order; 0 for any other collection
	/// A cable set's compiled routing, held while the snapshot lives; null for any other collection.
	const CompiledRouting* routing_;

	/// @brief The lane published under @p key.
	/// @return It, or nullptr when that lane has no nodes.
	[[nodiscard]] const PublishedLane* find(int32_t key) const;
	/// @brief Every entry, ascending by key.
	[[nodiscard]] std::span<const Entry> entries() const;

	/// @brief Every lane's base, ascending by key.
	[[nodiscard]] std::span<const Base> bases() const;
	/// @brief The base published under @p key.
	/// @return It, or nullopt when the collection has no such lane.
	[[nodiscard]] std::optional<int32_t> base(int32_t key) const;
	/// @brief A cable set's compiled routing.
	/// @return It, or nullptr for any other collection, or a cable set with none.
	[[nodiscard]] const CompiledRouting* routing() const { return routing_; }
	/// @brief A cable set's records, in its routing's order; empty for any other collection.
	[[nodiscard]] std::span<const synth::CableRecord> cables() const;
	/// @brief [interaction] Room for @p count entries and @p baseCount bases, holding @p cables' routing and a copy of
	///        its records, for a builder to fill before it is published.
	/// @return It, or nullptr when out of memory (nothing held).
	static LaneSnapshot* make(uint32_t count, uint32_t baseCount, CableStructure cables = {});
	/// @brief The entries of a snapshot being built.
	[[nodiscard]] std::span<Entry> entriesToFill();
	/// @brief The bases of a snapshot being built.
	[[nodiscard]] std::span<Base> basesToFill();
	/// @brief Free a snapshot made by make() (not its lanes); the destroy function AudioEngine::retireMemory() takes.
	static void destroy(void* snapshot);
};

} // namespace deluge::modulation
