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

#include "project/topology/ids.h"

#include <cstddef>
#include <span>
#include <vector>

class Drum;

namespace deluge::model {

/// @brief A kit's runtime drums, by id. It holds no order: the kit's rows record is the order. Every write holds the
///        render off (the kit's list edits do), so a render-tier read sees it whole.
class DrumPool {
public:
	/// @brief The drum with id @p id, or nullptr.
	[[nodiscard]] Drum* find(project::KitRowId id) const noexcept;
	/// @brief Hold @p drum under its id. False for a drum with no id, or an id held already.
	bool add(Drum* drum);
	/// @brief Hand back the drum held under @p id; nullptr when none is.
	[[nodiscard]] Drum* take(project::KitRowId id) noexcept;
	/// @brief Hold exactly the drums of @p drums that have ids.
	void assign(std::span<Drum* const> drums);
	/// @brief Every drum held, in id order: for a walk that needs no row order (a retired kit's let-go, teardown).
	[[nodiscard]] std::span<Drum* const> unordered() const noexcept { return drums_; }
	/// @brief How many drums it holds.
	[[nodiscard]] std::size_t size() const noexcept { return drums_.size(); }

private:
	std::vector<Drum*> drums_; ///< Sorted by id: a kit holds at most a few hundred drums.
};

} // namespace deluge::model
