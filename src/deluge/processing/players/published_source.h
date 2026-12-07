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

#include "project/lane_view.h"
#include <cstdint>

class ParamCollection;
namespace deluge::modulation {
struct LaneSnapshot;
}

namespace deluge::players {

/// @brief A handle on one collection's published set: what a player reads, never writes. Lanes come as the render
///        plays them (a working copy while recording, else the published snapshot); bases from the published bases.
class PublishedSource {
public:
	PublishedSource() = default;
	explicit PublishedSource(ParamCollection& collection) : collection_(&collection) {}

	[[nodiscard]] bool bound() const { return collection_ != nullptr; }
	/// @brief The lane @p key as the render plays it.
	[[nodiscard]] project::LaneView lane(int32_t key) const;
	/// @brief The base of lane @p key: the published one, else the model's (a collection not yet published).
	[[nodiscard]] int32_t base(int32_t key) const;
	/// @brief Whether its lanes come from the model (record mode, or a collection not yet published): they may change
	///        with no publish.
	[[nodiscard]] bool reads_model() const;
	/// @brief Whether lane @p key's base is held apart from the engine's cursor (published, or in the model).
	[[nodiscard]] bool base_held(int32_t key) const;
	/// @brief The published snapshot, or nullptr before the first publish.
	[[nodiscard]] const modulation::LaneSnapshot* snapshot() const;
	/// @brief A number that changes when what the set plays may have: a publish, a staged swap, a working copy made or
	///        ended.
	[[nodiscard]] uint32_t generation() const;
	/// @brief The collection, until a2c: commands are addressed by it and the view flag is keyed by its manager.
	[[nodiscard]] ParamCollection* collection() const { return collection_; }

private:
	ParamCollection* collection_{};
};

} // namespace deluge::players
