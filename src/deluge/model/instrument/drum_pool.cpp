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

#include "model/instrument/drum_pool.h"

#include "model/drum/drum.h"
#include "project/topology/ids.h"

#include <algorithm>
#include <cstdint>
#include <span>
#include <utility>
#include <vector>

namespace deluge::model {

namespace {

/// The id of @p drum, which the pool only holds drums with.
[[nodiscard]] uint32_t id_of(const Drum* drum) {
	return drum->id().value_or(0);
}

/// Where a drum with id @p id is, or goes, in @p drums.
[[nodiscard]] std::vector<Drum*>::const_iterator place_of(const std::vector<Drum*>& drums, uint32_t id) {
	return std::ranges::lower_bound(drums, id, {}, id_of);
}

} // namespace

Drum* DrumPool::find(project::KitRowId id) const noexcept {
	const auto at = place_of(drums_, std::to_underlying(id));
	return at != drums_.end() && id_of(*at) == std::to_underlying(id) ? *at : nullptr;
}

bool DrumPool::add(Drum* drum) {
	if (!drum->id()) {
		return false;
	}
	const auto at = place_of(drums_, *drum->id());
	if (at != drums_.end() && id_of(*at) == *drum->id()) {
		return false;
	}
	drums_.insert(at, drum);
	return true;
}

Drum* DrumPool::take(project::KitRowId id) noexcept {
	const auto at = place_of(drums_, std::to_underlying(id));
	if (at == drums_.end() || id_of(*at) != std::to_underlying(id)) {
		return nullptr;
	}
	Drum* drum = *at;
	drums_.erase(at);
	return drum;
}

void DrumPool::assign(std::span<Drum* const> drums) {
	drums_.clear();
	for (Drum* drum : drums) {
		if (drum->id()) {
			drums_.push_back(drum);
		}
	}
	std::ranges::sort(drums_, {}, id_of);
}

} // namespace deluge::model
