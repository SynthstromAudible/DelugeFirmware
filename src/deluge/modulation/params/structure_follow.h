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
/// @brief The one structure-follow step: a structural model edit (a cable added, a CC made) marks its owner and kind
/// in its song, and the publish has each marked engine set rebuild from the model's list before it publishes. Every
/// stateful kind follows through it; none keeps a follow of its own.

#include "project/owner_key.h"

#include <cstdint>
#include <optional>
#include <vector>

class Song;

namespace deluge::modulation {

/// @brief Which engine set of an owner follows a structural edit.
enum class StructureKind : uint8_t {
	Cables, ///< The sound's patch cable set, which compiles its routing.
	Ccs,    ///< The MIDI clip's CC collection.
};

/// @brief One owner's set of one kind, marked changed.
struct StructureMark {
	project::OwnerKey owner;
	StructureKind kind;
	bool operator==(const StructureMark&) const = default;
};

/// @brief A song's marks since its last publish point, each owner and kind once, in first-marked order.
class PendingStructure {
public:
	/// @brief Mark @p owner's set of @p kind (again: once).
	void mark(const project::OwnerKey& owner, StructureKind kind);
	/// @brief The marks, leaving none.
	[[nodiscard]] std::vector<StructureMark> take();
	[[nodiscard]] bool empty() const { return marks_.empty(); }

private:
	std::vector<StructureMark> marks_;
};

/// @brief [interaction] The model changed the structure of @p owner's set of @p kind in @p song: the set rebuilds from
///        the model's list at the next publish point, before it publishes. For cables, @p param (the param the edited
///        cable reaches, required: a cable mark without it is refused) has its patching recomputed after. Nothing where
///        @p song holds no such set.
void markStructureChanged(::Song& song, const project::OwnerKey& owner, StructureKind kind,
                          std::optional<uint8_t> param = std::nullopt);

/// @brief [interaction] As the publish point does for a marked set, now. An undo or redo calls it, as the
///        consequences reverted after it resolve their lanes through the set.
void followStructureNow(::Song& song, const project::OwnerKey& owner, StructureKind kind);

/// @brief What the publish point followed, finished once the walk has published it.
class FollowedStructure {
public:
	FollowedStructure() = default;
	FollowedStructure(FollowedStructure&&) noexcept = default;
	FollowedStructure& operator=(FollowedStructure&&) noexcept = default;
	~FollowedStructure();
	/// @brief Recompute what the followed sets changed (a cable set's patching), now they are published.
	void finish();

private:
	friend FollowedStructure followPendingStructure(::Song& song);
	struct Followed;
	std::vector<Followed> followed_;
};

/// @brief [interaction] Follow every mark of @p song (LanePublication::walkDirty, before it publishes).
[[nodiscard]] FollowedStructure followPendingStructure(::Song& song);

} // namespace deluge::modulation
