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

#include "model/edits/write_recorder.h"
#include "model/project_bridge/param_build.h"
#include "model/project_bridge/param_tree.h"
#include "model/song/song.h"
#include "modulation/params/lane_publication.h"
#include "modulation/params/param_manager.h"
#include "modulation/params/structure_follow.h"
#include "modulation/patch/patch_cable_set.h"
#include "plugin/types/param.h"
#include "project/backed_params.h"
#include "project/baselines.h"
#include "project/owner_key.h"
#include "project/param_address.h"
#include "project/topology/ids.h"

import std.compat;

namespace deluge::model {

void follow_baselines(::Song& song, const project::OwnerId& owner) {
	bridge::for_each_tree_manager(song, [&](const bridge::ParamOwnerKey& key, ParamManager& manager) {
		bool followed = false;
		for (ParamCollectionSummary& summary : manager.summaries) {
			ParamCollection* collection = summary.paramCollection;
			if (collection == nullptr) {
				break;
			}
			if (!collection->hasBaselineOwner(&song.project, owner)) {
				continue;
			}
			followed = true;
			modulation::markLanesChanged(*collection);
			PatchCableSet* cables = PatchCableSet::of(collection);
			// A route the set lacks plays at its owner's baseline: one that became nonzero, or 0, changes its patching
			if (cables != nullptr && cables->followBaselines().any()) {
				if (const auto* backed = std::get_if<project::BackedParamKey>(&key)) {
					song.pendingStructure.mark({.owner = backed->owner, .clip_id = backed->clip_id},
					                           modulation::StructureKind::Cables);
				}
			}
		}
		// What this clip plays moved with the baseline: the knobs showing it redraw (#5425's linked write notifies
		// the param changed)
		if (followed) {
			const std::optional<uint32_t> clip_id = std::visit(
			    [](const auto& k) -> std::optional<uint32_t> {
				    if constexpr (std::is_same_v<std::decay_t<decltype(k)>, project::ClipId>) {
					    return std::to_underlying(k);
				    }
				    else {
					    return k.clip_id;
				    }
			    },
			    key);
			modulation::tellViewPlayedValueChanged(project::OwnerKey{.owner = owner, .clip_id = clip_id});
		}
	});
}

void follow_all_baselines(::Song& song) {
	bridge::for_each_tree_manager(song, [&](const bridge::ParamOwnerKey& key, ParamManager& manager) {
		PatchCableSet* set = PatchCableSet::of(manager.getPatchCableSetAllowJibberish());
		const auto* backed = std::get_if<project::BackedParamKey>(&key);
		if (set == nullptr || backed == nullptr) {
			return;
		}
		PatchCableSet& cables = *set;
		(void)cables.followBaselines();
		// The lists changed under the sets (a load's pinned routes): each param a cable the player lacks, or plays
		// and the list no longer holds, reaches is patched again
		const std::bitset<kNumParamsForPatching> params = cables.paramsOutOfStep();
		for (size_t p = 0; p < params.size(); p++) {
			if (params.test(p)) {
				cables.markListChanged(static_cast<uint8_t>(p));
			}
		}
		const bool any = params.any();
		if (any) {
			// A load is followed at once: what plays after it is the song as read
			modulation::followStructureNow(song, {.owner = backed->owner, .clip_id = backed->clip_id},
			                               modulation::StructureKind::Cables);
		}
	});
}

void set_route_baseline(::Song& song, const project::OwnerId& owner, plugin::ParamId depth,
                        project::RouteBaseline route) {
	project::set_route_baseline(song.project, owner, depth, route, deluge::edits::recorder());
	follow_baselines(song, owner);
}

void set_cc_baseline(::Song& song, const project::OwnerId& owner, uint8_t cc, int32_t value) {
	project::set_cc_baseline(song.project, owner, cc, value, deluge::edits::recorder());
	if (value != 0) {
		for (const project::OwnerKey& set : project::gain_cc(song.project, owner, cc, deluge::edits::recorder())) {
			modulation::markStructureChanged(song, set, modulation::StructureKind::Ccs);
			modulation::followStructureNow(song, set, modulation::StructureKind::Ccs);
		}
	}
	follow_baselines(song, owner);
}

void set_baseline(::Song& song, const project::OwnerId& owner, plugin::ParamId id, int32_t value) {
	project::set_baseline(song.project, owner, id, value, deluge::edits::recorder());
	follow_baselines(song, owner);
}

} // namespace deluge::model
