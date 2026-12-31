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
module;

#include "project/capture_stores.h"
#include "project/captured_versions.h"
#include "project/containers.h"
#include "project/shared.h"
#include "project/topology/ids.h"
#include "project/topology/topology.h"

module deluge.project.step_retain;

import std.compat;
import deluge.project.retains;

namespace deluge::project {

namespace {

/// @return The kit rows of every track version whose kit @p pairs changed, and every drum they hold, once each.
model_vector<KitRowId> drums_named(const CapturedVersions& pairs) {
	model_vector<KitRowId> drums;
	for (const auto& pair : pairs.of<TrackRecords>()) {
		if (pair.before && pair.after && pair.before->device == pair.after->device) {
			continue;
		}
		for (const Shared<Track>* version : {&pair.before, &pair.after}) {
			if (!*version || !(*version)->device.kit) {
				continue;
			}
			for (const KitRow& row : (*version)->device.kit->rows) {
				if (!std::ranges::contains(drums, row.id)) {
					drums.push_back(row.id);
				}
			}
		}
	}
	for (const auto& pair : pairs.of<DrumRecords>()) {
		if (const KitRowId id{pair.key}; !std::ranges::contains(drums, id)) {
			drums.push_back(id);
		}
	}
	return drums;
}

/// @return The tracks @p pairs make or erase (one side empty), once each.
model_vector<TrackId> tracks_made_or_erased(const CapturedVersions& pairs) {
	model_vector<TrackId> tracks;
	for (const auto& pair : pairs.of<TrackRecords>()) {
		if (!pair.before != !pair.after && !std::ranges::contains(tracks, pair.key)) {
			tracks.push_back(pair.key);
		}
	}
	return tracks;
}

/// @return The clips whose place @p pairs make or erase (one side empty), once each.
model_vector<ClipId> clips_made_or_erased(const CapturedVersions& pairs) {
	model_vector<ClipId> clips;
	for (const auto& pair : pairs.of<ClipPlaceRecords>()) {
		if (!pair.before != !pair.after && !std::ranges::contains(clips, pair.key)) {
			clips.push_back(pair.key);
		}
	}
	return clips;
}

} // namespace

StepRetain::StepRetain(StoreRetains& retains, const CapturedVersions& pairs)
    : retains_{&retains}, drums_{drums_named(pairs)}, tracks_{tracks_made_or_erased(pairs)},
      clips_{clips_made_or_erased(pairs)} {
	// Every table's room first: past it, nothing throws, so none is retained without the others. A throw here leaves
	// the constructor, so no destructor releases what was never retained
	retains.drums.reserve(drums_.size());
	retains.tracks.reserve(tracks_.size());
	retains.clips.reserve(clips_.size());
	retains.drums.retain(drums_);
	retains.tracks.retain(tracks_);
	retains.clips.retain(clips_);
}

void StepRetain::release() {
	StoreRetains* const retains = std::exchange(retains_, nullptr);
	if (retains == nullptr) {
		return;
	}
	const model_vector<KitRowId> drums = std::move(drums_);
	const model_vector<TrackId> tracks = std::move(tracks_);
	const model_vector<ClipId> clips = std::move(clips_);
	drums_.clear();
	tracks_.clear();
	clips_.clear();
	for (const KitRowId id : drums) {
		retains->drums.release(id);
	}
	for (const TrackId id : tracks) {
		retains->tracks.release(id);
	}
	for (const ClipId id : clips) {
		retains->clips.release(id);
	}
}

} // namespace deluge::project
