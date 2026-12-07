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

#include "processing/players/published_source.h"
#include "modulation/automation/auto_param.h"
#include "modulation/params/lane_snapshot.h"
#include "modulation/params/param_collection.h"
#include "project/param_automation.h"

namespace deluge::players {

project::LaneView PublishedSource::lane(int32_t key) const {
	return collection_->playedLane(key);
}

int32_t PublishedSource::base(int32_t key) const {
	if (const modulation::LaneSnapshot* published = collection_->published()) {
		if (const std::optional<int32_t> base = published->base(key)) {
			return *base;
		}
	}
	if (const project::DocAutoParam* lane = collection_->findDocParamForKey(key)) {
		return lane->current_value;
	}
	// A lane the model does not hold (a default never written): what the engine plays for it, as the render played
	const AutoParam* cursor = collection_->cursorFor(key);
	return cursor != nullptr ? cursor->getCurrentValue() : 0;
}

const modulation::LaneSnapshot* PublishedSource::snapshot() const {
	return collection_->published();
}

uint32_t PublishedSource::generation() const {
	return (collection_->publications() << 16) ^ collection_->workingCopyChanges();
}

} // namespace deluge::players
