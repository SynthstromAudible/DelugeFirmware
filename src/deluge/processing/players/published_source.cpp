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
#include "memory/heaps.h"
#include "modulation/automation/auto_param.h"
#include "modulation/params/lane_publication.h"
#include "modulation/params/lane_snapshot.h"
#include "modulation/params/param_collection.h"
#include "project/lane_view.h"
#include "project/param_automation.h"
#include "project/param_layers.h"
import std.compat;

namespace deluge::players {

project::LaneView PublishedSource::lane(int32_t key) const {
	return collection_->playedLane(key);
}

int32_t PublishedSource::base(int32_t key) const {
	const modulation::LaneSnapshot* published = snapshot();
	if (published != nullptr) {
		if (const std::optional<int32_t> value = published->base_value(key)) {
			return *value;
		}
	}
	if (memory::onRenderTier()) {
		if (published == nullptr) {
			modulation::noteRenderUnpublishedRead(); // a collection not yet published: the render reads no model
		}
		return 0;
	}
	if (const project::DocAutoParam* lane = collection_->readDocParamForKey(key)) {
		return project::base_value(collection_->baselineOf(key), *lane, collection_->paramRange());
	}
	return 0; // a lane neither the model nor its publication holds
}

project::ParamRange PublishedSource::range() const {
	return collection_->paramRange();
}

const modulation::LaneSnapshot* PublishedSource::snapshot() const {
	return memory::onRenderTier() ? collection_->played() : collection_->newest();
}

uint32_t PublishedSource::generation() const {
	// Counted with the snapshot it returns: the render's at each take or swap, the interaction tier's at each build.
	// The two counts are apart: a set bound on the interaction tier and followed on the render sees its generation
	// change once at its first follow, and reads its lanes again then
	const uint32_t publications =
	    memory::onRenderTier() ? collection_->publications() : collection_->newestPublications();
	return (publications << 16) ^ collection_->workingCopyChanges();
}

} // namespace deluge::players
