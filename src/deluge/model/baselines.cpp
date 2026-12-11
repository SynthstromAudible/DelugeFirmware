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

#include "model/baselines.h"

#include "model/project_bridge/param_build.h"
#include "model/song/song.h"
#include "modulation/params/lane_publication.h"
#include "modulation/params/param_manager.h"
#include "project/baselines.h"

namespace deluge::model {

void set_baseline(::Song& song, const project::OwnerId& owner, plugin::ParamId id, int32_t value) {
	project::set_baseline(song.project, owner, id, value);
	bridge::for_each_tree_manager(song, [&](const bridge::ParamOwnerKey&, ParamManager& manager) {
		for (ParamCollectionSummary& summary : manager.summaries) {
			ParamCollection* collection = summary.paramCollection;
			if (collection == nullptr) {
				break;
			}
			if (collection->hasBaselineOwner(&song.project.baselines, owner)) {
				modulation::markLanesChanged(*collection);
			}
		}
	});
}

} // namespace deluge::model
