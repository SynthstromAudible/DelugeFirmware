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

#include "definitions.h"
#include "modulation/params/cable_structure.h"
#include "project/lane_view.h"
#include "project/node_state.h"
#include "project/param_automation.h"
#include "project/param_layers.h"

import std.compat;
import deluge.instruments.classic.patch;

namespace deluge::modulation {

#if ALPHA_OR_BETA_VERSION
/// [render] or [interaction] The bytes of every published lane and snapshot not yet freed.
extern std::atomic<uint32_t> publishedBytes;
#endif

/// @brief One lane as the render plays it: its clip offset and nodes (offsets), immutable once made. Its values come
///        from its owner's baseline when it is played, so a baseline change publishes no lane. One allocation in
///        SDRAM, the nodes after the header. Snapshots share it: it counts the snapshots holding it, and goes with the
///        last of them.
struct PublishedLane {
	uint32_t clip_offset_low;
	uint32_t clip_offset_high;
	uint32_t count;
	project::NodeStateId node_state; ///< the version of the lane's nodes it copies
	bool absolute_nodes;
	/// [interaction] The snapshots holding it: only the interaction tier builds, shares and frees snapshots, and the
	/// render never reads it.
	mutable uint32_t holders_{1};

	/// @brief The lane's offset from its owner's baseline.
	[[nodiscard]] int64_t clip_offset() const {
		return static_cast<int64_t>((uint64_t{clip_offset_high} << 32) | clip_offset_low);
	}
	/// @brief The lane as a read-only view, over its owner's baseline and its param's range in @p frame.
	[[nodiscard]] project::LaneView view(project::LaneFrame frame) const;
	/// @brief Whether it holds exactly @p lane: the same clip offset and the same version of its nodes.
	[[nodiscard]] bool equals(const project::DocAutoParam& lane) const;

	/// @return [interaction] How many snapshots hold it.
	[[nodiscard]] uint32_t holders() const noexcept { return holders_; }

	/// @brief [interaction] A copy of @p lane, held by the snapshot it is made for.
	/// @return The copy, or nullptr when out of memory.
	static const PublishedLane* copyOf(const project::DocAutoParam& lane);
	/// @brief [interaction] Another snapshot holds @p lane.
	static void hold(const PublishedLane& lane) noexcept;
	/// @brief [interaction] A snapshot holding @p lane lets go of it: freed when it was the last.
	static void release(const PublishedLane& lane) noexcept;
};

#if ALPHA_OR_BETA_VERSION
/// @brief [interaction] How many lanes PublishedLane::copyOf() has copied (wrapping): a publish that shares every lane
///        copies none. Counted in alpha and beta builds only, as publishedBytes is.
[[nodiscard]] uint32_t publishedLaneCopies();
#endif

/// @brief A collection's lanes as the render plays them, immutable once published: each lane that has nodes, by its
///        paramId, which no re-patch or MIDI learn changes, and every lane's base by the same key. One allocation in
///        SDRAM: the header, the entries, then the bases.
struct alignas(alignof(void*)) LaneSnapshot {
	struct Entry {
		int32_t key; ///< the lane's paramId
		const PublishedLane* lane;
	};

	/// One lane's clip offset, nodes or not, and the baseline it is an offset from, published together so the render
	/// never pairs a new baseline with an old offset.
	struct Base {
		int32_t key; ///< the lane's paramId
		uint32_t clip_offset_low;
		uint32_t clip_offset_high;
		int32_t baseline; ///< its owner's baseline for the lane

		[[nodiscard]] int64_t clip_offset() const {
			return static_cast<int64_t>((uint64_t{clip_offset_high} << 32) | clip_offset_low);
		}
		static Base of(int32_t key, int64_t clip_offset, int32_t baseline = 0) {
			const auto bits = static_cast<uint64_t>(clip_offset);
			return {.key = key,
			        .clip_offset_low = static_cast<uint32_t>(bits),
			        .clip_offset_high = static_cast<uint32_t>(bits >> 32),
			        .baseline = baseline};
		}
	};
	uint32_t count;      ///< entries, ascending by key; only lanes with nodes
	uint32_t baseCount;  ///< bases, ascending by key; every lane
	uint32_t cableCount; ///< a cable set's records, in its routing's order; 0 for any other collection
	/// A cable set's compiled routing, held while the snapshot lives; null for any other collection.
	const CompiledRouting* routing_;
	/// The range its params play within (a cable set's depths, else the full int32 range).
	project::ParamRange range{project::kFullRange};

	/// @brief The lane published under @p key.
	/// @return It, or nullptr when that lane has no nodes.
	[[nodiscard]] const PublishedLane* find(int32_t key) const;
	/// @brief Every entry, ascending by key.
	[[nodiscard]] std::span<const Entry> entries() const;

	/// @brief Every lane's clip offset, ascending by key.
	[[nodiscard]] std::span<const Base> bases() const;
	/// @brief The clip offset published under @p key.
	/// @return It, or nullopt when the collection has no such lane.
	[[nodiscard]] std::optional<int64_t> clip_offset(int32_t key) const;
	/// @brief The frame lane @p key plays in: the baseline published with its clip offset (0 when it has none).
	[[nodiscard]] project::LaneFrame frame(int32_t key) const;
	/// @brief The value published under @p key: its clip offset over its baseline.
	/// @return It, or nullopt when the collection has no such lane.
	[[nodiscard]] std::optional<int32_t> base_value(int32_t key) const;
	/// @brief A cable set's compiled routing.
	/// @return It, or nullptr for any other collection, or a cable set with none.
	[[nodiscard]] const CompiledRouting* routing() const { return routing_; }
	/// @brief A cable set's records, in its routing's order; empty for any other collection.
	[[nodiscard]] std::span<const instruments::classic::patch::CableRecord> cables() const;
	/// @brief [interaction] Room for @p count entries and @p baseCount bases, holding @p cables' routing and a copy of
	///        its records, for a builder to fill before it is published.
	/// @return It, or nullptr when out of memory (nothing held).
	static LaneSnapshot* make(uint32_t count, uint32_t baseCount, CableStructure cables = {});
	/// @brief The entries of a snapshot being built.
	[[nodiscard]] std::span<Entry> entriesToFill();
	/// @brief The bases of a snapshot being built.
	[[nodiscard]] std::span<Base> basesToFill();
	/// @brief [interaction] Free a snapshot made by make(), letting go of each of its lanes (PublishedLane::release()):
	///        the destroy function AudioEngine::retireMemory() takes. Every entry must be filled.
	static void release(void* snapshot);
	/// @brief [interaction] Free a snapshot made by make() whose first @p filled entries alone hold lanes (a build
	///        that ran out of memory part way), letting go of those.
	static void release_filled(LaneSnapshot* snapshot, std::size_t filled) noexcept;
};

} // namespace deluge::modulation
